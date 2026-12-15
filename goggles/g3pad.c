/*
 * g3pad: make the DJI Goggles 3 appear to its USB host (phone, handheld or PC) as a standard HID gamepad,
 * driven by the DJI FPV Remote Controller 3 stick packets.
 *
 *   g3pad /dev/usb-ffs/hid
 *
 * - Stick source: datagrams of 13 bytes on the abstract unix socket "\0g3stick", published by
 *   g3hook.so inside dji_gfsk_agent (~195 Hz).
 * - USB: FunctionFS (the kernel has no f_hid). We write HID interface + HID class + interrupt-IN
 *   endpoint descriptors to ep0, answer interface setup requests (GET_DESCRIPTOR report/HID,
 *   SET_IDLE, SET_PROTOCOL, GET_REPORT) and write 11-byte input reports to ep1.
 *
 * Packet: b1..b6 = 4 x 11-bit LE channels (192..1792): ch0 right X, ch1 right Y (up=high),
 * ch2 left Y (up=high), ch3 left X. b10 = switch bits, b12 = button bits.
 * Report: X,Y (left), Z,Rz (right) as uint16 0..1600 (Y axes inverted so up = low, the HID/Android
 * convention), then 16 buttons: b12 bits -> 1..8, b10 bits -> 9..16, then a heartbeat byte (Dial).
 *
 * Heartbeat (2026-12-07): the host's input layer reports an axis only when its value changes, so
 * sticks held still sent the host nothing and a simulator's 1 s freshness check read that as NO SIGNAL
 * (motors cut, disarmed mid-flight). The Dial flips between 0 and 255 every HB_EVERY fresh stick
 * packets, so a live link always changes something. It only moves on new packets from g3hook: when the
 * RC3 link stops, the resent report is frozen and the host still fails safe. Dial sorts after Rz, so
 * hosts that number axes by usage (Windows, SDL) keep X,Y,Z,Rz as axes 0..3.
 */
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usb/ch9.h>
#include <linux/usb/functionfs.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define REPORT_LEN 11
#define HB_EVERY 8   /* heartbeat flips every 8 stick packets: ~12 Hz at ~195 packets/s */

static const uint8_t report_desc[] = {
    0x05, 0x01,             /* Usage Page (Generic Desktop) */
    0x09, 0x05,             /* Usage (Game Pad) */
    0xA1, 0x01,             /* Collection (Application) */
    0x15, 0x00,             /*   Logical Minimum (0) */
    0x26, 0x40, 0x06,       /*   Logical Maximum (1600) */
    0x75, 0x10,             /*   Report Size (16) */
    0x95, 0x04,             /*   Report Count (4) */
    0x09, 0x30,             /*   Usage (X)  left stick X */
    0x09, 0x31,             /*   Usage (Y)  left stick Y */
    0x09, 0x32,             /*   Usage (Z)  right stick X */
    0x09, 0x35,             /*   Usage (Rz) right stick Y */
    0x81, 0x02,             /*   Input (Data,Var,Abs) */
    0x05, 0x09,             /*   Usage Page (Button) */
    0x19, 0x01,             /*   Usage Minimum (1) */
    0x29, 0x10,             /*   Usage Maximum (16) */
    0x15, 0x00,             /*   Logical Minimum (0) */
    0x25, 0x01,             /*   Logical Maximum (1) */
    0x75, 0x01,             /*   Report Size (1) */
    0x95, 0x10,             /*   Report Count (16) */
    0x81, 0x02,             /*   Input (Data,Var,Abs) */
    0x05, 0x01,             /*   Usage Page (Generic Desktop) */
    0x09, 0x37,             /*   Usage (Dial)  the heartbeat */
    0x15, 0x00,             /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00,       /*   Logical Maximum (255) */
    0x75, 0x08,             /*   Report Size (8) */
    0x95, 0x01,             /*   Report Count (1) */
    0x81, 0x02,             /*   Input (Data,Var,Abs) */
    0xC0                    /* End Collection */
};

struct hid_class_desc {
    uint8_t bLength, bDescriptorType;
    uint16_t bcdHID;
    uint8_t bCountryCode, bNumDescriptors, bClassDescriptorType;
    uint16_t wDescriptorLength;
} __attribute__((packed));

struct func_descs {
    struct usb_interface_descriptor intf;
    struct hid_class_desc hid;
    struct usb_endpoint_descriptor_no_audio ep;
} __attribute__((packed));

struct ss_func_descs {
    struct usb_interface_descriptor intf;
    struct hid_class_desc hid;
    struct usb_endpoint_descriptor_no_audio ep;
    struct usb_ss_ep_comp_descriptor comp;
} __attribute__((packed));

static struct {
    struct usb_functionfs_descs_head_v2 header;
    uint32_t fs_count, hs_count, ss_count;
    struct func_descs fs, hs;
    struct ss_func_descs ss;
} __attribute__((packed)) descriptors;

#define STR_IFACE "G3 FPV Gamepad"
static struct {
    struct usb_functionfs_strings_head header;
    struct {
        uint16_t code;
        char str1[sizeof(STR_IFACE)];
    } __attribute__((packed)) lang0;
} __attribute__((packed)) strings;

static void fill_func(struct func_descs *d, uint8_t interval) {
    d->intf = (struct usb_interface_descriptor){
        .bLength = USB_DT_INTERFACE_SIZE, .bDescriptorType = USB_DT_INTERFACE,
        .bInterfaceNumber = 0, .bNumEndpoints = 1, .bInterfaceClass = USB_CLASS_HID,
        .bInterfaceSubClass = 0, .bInterfaceProtocol = 0, .iInterface = 1};
    d->hid = (struct hid_class_desc){
        .bLength = sizeof(struct hid_class_desc), .bDescriptorType = 0x21, .bcdHID = htole16(0x0111),
        .bCountryCode = 0, .bNumDescriptors = 1, .bClassDescriptorType = 0x22,
        .wDescriptorLength = htole16(sizeof(report_desc))};
    d->ep = (struct usb_endpoint_descriptor_no_audio){
        .bLength = USB_DT_ENDPOINT_SIZE, .bDescriptorType = USB_DT_ENDPOINT,
        .bEndpointAddress = 1 | USB_DIR_IN, .bmAttributes = USB_ENDPOINT_XFER_INT,
        .wMaxPacketSize = htole16(16), .bInterval = interval};
}

static void build_descriptors(void) {
    memset(&descriptors, 0, sizeof(descriptors));
    descriptors.header.magic = htole32(FUNCTIONFS_DESCRIPTORS_MAGIC_V2);
    descriptors.header.length = htole32(sizeof(descriptors));
    descriptors.header.flags = htole32(FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC | FUNCTIONFS_HAS_SS_DESC);
    descriptors.fs_count = htole32(3);
    descriptors.hs_count = htole32(3);
    descriptors.ss_count = htole32(4);
    fill_func(&descriptors.fs, 1);      /* FS: 1 ms */
    fill_func(&descriptors.hs, 4);      /* HS: 2^(4-1) x 125 us = 1 ms */
    struct func_descs tmp;
    fill_func(&tmp, 4);
    descriptors.ss.intf = tmp.intf;
    descriptors.ss.hid = tmp.hid;
    descriptors.ss.ep = tmp.ep;
    descriptors.ss.comp = (struct usb_ss_ep_comp_descriptor){
        .bLength = USB_DT_SS_EP_COMP_SIZE, .bDescriptorType = USB_DT_SS_ENDPOINT_COMP,
        .bMaxBurst = 0, .bmAttributes = 0, .wBytesPerInterval = htole16(16)};

    memset(&strings, 0, sizeof(strings));
    strings.header.magic = htole32(FUNCTIONFS_STRINGS_MAGIC);
    strings.header.length = htole32(sizeof(strings));
    strings.header.str_count = htole32(1);
    strings.header.lang_count = htole32(1);
    strings.lang0.code = htole16(0x0409);
    memcpy(strings.lang0.str1, STR_IFACE, sizeof(STR_IFACE));
}

/* ---- shared state ---- */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static uint8_t g_report[REPORT_LEN];
static unsigned long g_seq, g_pkts, g_sent;
static volatile int g_enabled, g_stop;
static char g_dir[256];

static uint16_t ch_val(int raw, int invert) {
    int v = raw - 192;
    if (v < 0) v = 0;
    if (v > 1600) v = 1600;
    return (uint16_t)(invert ? 1600 - v : v);
}

static void packet_to_report(const uint8_t *b, uint8_t *r) {
    uint64_t v = 0;
    for (int i = 0; i < 6; i++) v |= (uint64_t)b[1 + i] << (8 * i);
    int ch[4];
    for (int i = 0; i < 4; i++) ch[i] = (int)((v >> (11 * i)) & 0x7ff);
    uint16_t ax[4] = {ch_val(ch[3], 0), ch_val(ch[2], 1), ch_val(ch[0], 0), ch_val(ch[1], 1)};
    for (int i = 0; i < 4; i++) { r[2 * i] = ax[i] & 0xff; r[2 * i + 1] = ax[i] >> 8; }
    r[8] = b[12];
    r[9] = b[10];
}

/* ---- stick receiver ---- */
static void *stick_thread(void *arg) {
    (void)arg;
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = {0};
    a.sun_family = AF_UNIX;
    memcpy(a.sun_path, "\0g3stick", 8);
    if (bind(s, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 8)) {
        perror("bind \\0g3stick");
        return NULL;
    }
    printf("listening for stick packets on @g3stick\n");
    uint8_t b[64];
    while (!g_stop) {
        ssize_t n = recv(s, b, sizeof(b), 0);
        if (n != 13) continue;
        uint8_t r[REPORT_LEN];
        packet_to_report(b, r);
        pthread_mutex_lock(&g_mu);
        r[10] = ((g_pkts / HB_EVERY) & 1) ? 255 : 0;   /* the heartbeat: changes only with fresh packets */
        memcpy(g_report, r, REPORT_LEN);
        g_seq++;
        g_pkts++;
        pthread_cond_signal(&g_cv);
        pthread_mutex_unlock(&g_mu);
    }
    return NULL;
}

/* ---- report sender: writes a report whenever new stick data arrives (or every 50 ms) ---- */
static void *report_thread(void *arg) {
    (void)arg;
    int ep1 = -1;
    unsigned long last_seq = 0;
    while (!g_stop) {
        if (!g_enabled) {
            if (ep1 >= 0) { close(ep1); ep1 = -1; }
            usleep(20000);
            continue;
        }
        if (ep1 < 0) {
            char p[300];
            snprintf(p, sizeof(p), "%s/ep1", g_dir);
            ep1 = open(p, O_RDWR);
            if (ep1 < 0) { perror("open ep1"); usleep(200000); continue; }
            printf("ep1 open, sending reports\n");
        }
        uint8_t r[REPORT_LEN];
        pthread_mutex_lock(&g_mu);
        if (g_seq == last_seq) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 50 * 1000000;
            if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
            pthread_cond_timedwait(&g_cv, &g_mu, &ts);
        }
        last_seq = g_seq;
        memcpy(r, g_report, REPORT_LEN);
        pthread_mutex_unlock(&g_mu);
        ssize_t w = write(ep1, r, REPORT_LEN);   /* blocks until the host polls */
        if (w < 0) {
            if (errno != ESHUTDOWN && errno != EINTR) perror("write ep1");
            close(ep1);
            ep1 = -1;
            usleep(50000);
        } else {
            g_sent++;
        }
    }
    return NULL;
}

static const char *ev_name(int t) {
    switch (t) {
        case FUNCTIONFS_BIND: return "BIND";
        case FUNCTIONFS_UNBIND: return "UNBIND";
        case FUNCTIONFS_ENABLE: return "ENABLE";
        case FUNCTIONFS_DISABLE: return "DISABLE";
        case FUNCTIONFS_SETUP: return "SETUP";
        case FUNCTIONFS_SUSPEND: return "SUSPEND";
        case FUNCTIONFS_RESUME: return "RESUME";
        default: return "?";
    }
}

static void handle_setup(int ep0, const struct usb_ctrlrequest *s) {
    uint16_t value = le16toh(s->wValue), length = le16toh(s->wLength);
    int in = s->bRequestType & USB_DIR_IN;
    printf("SETUP type %02x req %02x val %04x idx %04x len %u\n", s->bRequestType, s->bRequest, value,
           le16toh(s->wIndex), length);
    if (s->bRequest == USB_REQ_GET_DESCRIPTOR && in) {
        if ((value >> 8) == 0x22) {
            size_t n = sizeof(report_desc) < length ? sizeof(report_desc) : length;
            if (write(ep0, report_desc, n) < 0) perror("ep0 write report desc");
            return;
        }
        if ((value >> 8) == 0x21) {
            size_t n = sizeof(struct hid_class_desc) < length ? sizeof(struct hid_class_desc) : length;
            if (write(ep0, &descriptors.hs.hid, n) < 0) perror("ep0 write hid desc");
            return;
        }
    }
    if ((s->bRequestType & USB_TYPE_MASK) == USB_TYPE_CLASS) {
        switch (s->bRequest) {
            case 0x01: { /* GET_REPORT */
                uint8_t r[REPORT_LEN];
                pthread_mutex_lock(&g_mu);
                memcpy(r, g_report, REPORT_LEN);
                pthread_mutex_unlock(&g_mu);
                if (write(ep0, r, length < REPORT_LEN ? length : REPORT_LEN) < 0) perror("ep0 GET_REPORT");
                return;
            }
            case 0x0a: /* SET_IDLE */
            case 0x0b: /* SET_PROTOCOL */
            case 0x09: /* SET_REPORT (ignored) */ {
                uint8_t junk[64];
                if (read(ep0, junk, length < sizeof(junk) ? length : sizeof(junk)) < 0) perror("ep0 ack");
                return;
            }
            case 0x02: /* GET_IDLE */
            case 0x03: { /* GET_PROTOCOL */
                uint8_t z = s->bRequest == 0x03 ? 1 : 0;
                if (write(ep0, &z, length ? 1 : 0) < 0) perror("ep0 get");
                return;
            }
        }
    }
    /* unsupported: stall by doing I/O in the wrong direction */
    uint8_t junk;
    if (in) { if (read(ep0, &junk, 0) < 0) { /* stalled */ } }
    else { if (write(ep0, &junk, 0) < 0) { /* stalled */ } }
}

static void on_signal(int s) { (void)s; g_stop = 1; }

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <functionfs mount dir>\n", argv[0]); return 2; }
    setvbuf(stdout, NULL, _IOLBF, 0);
    snprintf(g_dir, sizeof(g_dir), "%s", argv[1]);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    /* default report until packets arrive: sticks centred, throttle (left Y) at the bottom, no buttons */
    uint8_t centre[13] = {0, 0xda, 0x03, 0x1f, 0x30, 0xc0, 0x07, 0x40, 0, 0x12, 0, 0, 0};
    packet_to_report(centre, g_report);
    g_report[8] = g_report[9] = 0;

    build_descriptors();
    char p[300];
    snprintf(p, sizeof(p), "%s/ep0", g_dir);
    int ep0 = open(p, O_RDWR);
    if (ep0 < 0) { perror("open ep0"); return 1; }
    if (write(ep0, &descriptors, sizeof(descriptors)) < 0) { perror("write descriptors"); return 1; }
    if (write(ep0, &strings, sizeof(strings)) < 0) { perror("write strings"); return 1; }
    printf("descriptors written (%zu + %zu B); waiting for the host\n", sizeof(descriptors), sizeof(strings));

    pthread_t st, rt;
    pthread_create(&st, NULL, stick_thread, NULL);
    pthread_create(&rt, NULL, report_thread, NULL);

    time_t last = time(NULL);
    while (!g_stop) {
        struct pollfd pf = {.fd = ep0, .events = POLLIN};
        int pr = poll(&pf, 1, 1000);
        if (pr > 0 && (pf.revents & POLLIN)) {
            struct usb_functionfs_event ev[4];
            ssize_t n = read(ep0, ev, sizeof(ev));
            for (int i = 0; n > 0 && i < (int)(n / (ssize_t)sizeof(ev[0])); i++) {
                if (ev[i].type != FUNCTIONFS_SETUP) printf("event %s\n", ev_name(ev[i].type));
                switch (ev[i].type) {
                    case FUNCTIONFS_ENABLE: g_enabled = 1; break;
                    case FUNCTIONFS_DISABLE:
                    case FUNCTIONFS_UNBIND: g_enabled = 0; break;
                    case FUNCTIONFS_SETUP: handle_setup(ep0, &ev[i].u.setup); break;
                }
            }
        }
        if (time(NULL) - last >= 5) {
            last = time(NULL);
            printf("status: enabled %d, stick packets %lu, reports sent %lu\n", g_enabled, g_pkts, g_sent);
        }
    }
    printf("exiting\n");
    return 0;
}
