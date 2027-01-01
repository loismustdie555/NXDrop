// Takes the place of libusb: programs that use it see one Nintendo Switch, which is really tests/mtp_server.
#include <libusb-1.0/libusb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
struct libusb_context { int x; }; struct libusb_device { int x; }; struct libusb_device_handle { int fd; };
static struct libusb_context C; static struct libusb_device D; static struct libusb_device_handle H = {-1};
static struct libusb_endpoint_descriptor E[3] = {{7, 5, 0x81, 2, 512, 0, 0, 0, 0, 0}, {7, 5, 0x01, 2, 512, 0, 0, 0, 0, 0}, {7, 5, 0x82, 3, 0x1c, 6, 0, 0, 0, 0}};
static struct libusb_interface_descriptor I = {9, 4, 0, 0, 3, 6, 1, 1, 0, E, 0, 0};
static struct libusb_interface F = {&I, 1};
static struct libusb_config_descriptor G = {9, 2, 39, 1, 1, 0, 0xc0, 0, &F, 0, 0};
static int all(void *b, size_t n, int w) { size_t k = 0; while (k < n) { ssize_t r = w ? write(H.fd, (char *)b + k, n - k) : read(H.fd, (char *)b + k, n - k); if (r <= 0) return 0; k += r; } return 1; }
int libusb_init(libusb_context **c) { if (c) *c = &C; return 0; }
int libusb_init_context(libusb_context **c, const struct libusb_init_option *o, int n) { (void)o; (void)n; if (c) *c = &C; return 0; }
void libusb_exit(libusb_context *c) { (void)c; }
void libusb_set_debug(libusb_context *c, int l) { (void)c; (void)l; }
int libusb_set_option(libusb_context *c, enum libusb_option o, ...) { (void)c; (void)o; return 0; }
const char *libusb_error_name(int e) { (void)e; return "error"; }
const char *libusb_strerror(int e) { (void)e; return "error"; }
ssize_t libusb_get_device_list(libusb_context *c, libusb_device ***l) { (void)c; *l = calloc(2, sizeof **l); (*l)[0] = &D; return 1; }
void libusb_free_device_list(libusb_device **l, int u) { (void)u; free(l); }
libusb_device *libusb_ref_device(libusb_device *d) { return d; }
void libusb_unref_device(libusb_device *d) { (void)d; }
libusb_device *libusb_get_device(libusb_device_handle *h) { (void)h; return &D; }
uint8_t libusb_get_bus_number(libusb_device *d) { (void)d; return 1; }
uint8_t libusb_get_device_address(libusb_device *d) { (void)d; return 5; }
int libusb_get_device_descriptor(libusb_device *d, struct libusb_device_descriptor *o) { (void)d; struct libusb_device_descriptor x = {18, 1, 0x200, 0, 0, 0, 64, 0x057e, 0x201d, 0x100, 1, 2, 3, 1}; *o = x; return 0; }
int libusb_get_config_descriptor(libusb_device *d, uint8_t i, struct libusb_config_descriptor **o) { (void)d; (void)i; *o = &G; return 0; }
int libusb_get_active_config_descriptor(libusb_device *d, struct libusb_config_descriptor **o) { (void)d; *o = &G; return 0; }
void libusb_free_config_descriptor(struct libusb_config_descriptor *c) { (void)c; }
int libusb_get_configuration(libusb_device_handle *h, int *c) { (void)h; *c = 1; return 0; }
int libusb_set_configuration(libusb_device_handle *h, int c) { (void)h; (void)c; return 0; }
int libusb_open(libusb_device *d, libusb_device_handle **h) {
    (void)d; *h = &H;
    if (H.fd < 0) { struct sockaddr_un a = {AF_UNIX, ""}; strncpy(a.sun_path, getenv("NXD_SOCKET"), sizeof a.sun_path - 1); H.fd = socket(AF_UNIX, SOCK_STREAM, 0); if (connect(H.fd, (struct sockaddr *)&a, sizeof a)) { H.fd = -1; return -4; } }
    return 0;
}
void libusb_close(libusb_device_handle *h) { (void)h; }
int libusb_kernel_driver_active(libusb_device_handle *h, int i) { (void)h; (void)i; return 0; }
int libusb_detach_kernel_driver(libusb_device_handle *h, int i) { (void)h; (void)i; return 0; }
int libusb_attach_kernel_driver(libusb_device_handle *h, int i) { (void)h; (void)i; return 0; }
int libusb_claim_interface(libusb_device_handle *h, int i) { (void)h; (void)i; return 0; }
int libusb_release_interface(libusb_device_handle *h, int i) { (void)h; (void)i; return 0; }
int libusb_set_interface_alt_setting(libusb_device_handle *h, int i, int a) { (void)h; (void)i; (void)a; return 0; }
int libusb_reset_device(libusb_device_handle *h) { (void)h; return 0; }
int libusb_clear_halt(libusb_device_handle *h, unsigned char e) { (void)h; (void)e; return 0; }
int libusb_get_string_descriptor_ascii(libusb_device_handle *h, uint8_t i, unsigned char *d, int n) { (void)h; const char *s = i == 1 ? "Nintendo" : i == 2 ? "Nintendo Switch" : "XAJ1"; snprintf((char *)d, n, "%s", s); return (int)strlen(s); }
int libusb_control_transfer(libusb_device_handle *h, uint8_t t, uint8_t r, uint16_t v, uint16_t i, unsigned char *d, uint16_t n, unsigned int to) { (void)h; (void)t; (void)r; (void)v; (void)i; (void)d; (void)n; (void)to; return -9; }
int libusb_get_max_packet_size(libusb_device *d, unsigned char e) { (void)d; (void)e; return 512; }
int libusb_bulk_transfer(libusb_device_handle *h, unsigned char e, unsigned char *d, int n, int *got, unsigned int to) {
    (void)h; (void)to; uint32_t m[2] = {e & 0x80 ? 2 : 1, (uint32_t)n}; int32_t r;
    if (!all(m, 8, 1) || (m[0] == 1 && !all(d, n, 1)) || !all(&r, 4, 0) || r < 0) return -4;
    if (m[0] == 2 && r > 0 && !all(d, r, 0)) return -4;
    if (got) *got = r;
    return 0;
}
int libusb_interrupt_transfer(libusb_device_handle *h, unsigned char e, unsigned char *d, int n, int *got, unsigned int to) { (void)h; (void)e; (void)d; (void)n; (void)to; if (got) *got = 0; return -7; }
struct libusb_transfer *libusb_alloc_transfer(int n) { (void)n; return calloc(1, sizeof(struct libusb_transfer)); }
void libusb_free_transfer(struct libusb_transfer *t) { free(t); }
int libusb_submit_transfer(struct libusb_transfer *t) { (void)t; return -12; }
int libusb_cancel_transfer(struct libusb_transfer *t) { (void)t; return 0; }
int libusb_handle_events_timeout(libusb_context *c, struct timeval *t) { (void)c; (void)t; return 0; }
int libusb_handle_events_timeout_completed(libusb_context *c, struct timeval *t, int *d) { (void)c; (void)t; (void)d; return 0; }
int libusb_handle_events(libusb_context *c) { (void)c; return 0; }
