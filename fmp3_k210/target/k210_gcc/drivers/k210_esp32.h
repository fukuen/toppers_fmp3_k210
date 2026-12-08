/*
 * K210 ESP32 WiFi bridge (Maixduino)
 *
 * The Maixduino ESP32 runs the Arduino NINA-W102 firmware
 * (https://github.com/sipeed/Maixduino_esp32_fimware) and is
 * connected to K210 SPI1 with a GPIO chip select and an active-low
 * READY handshake.
 */
#ifndef K210_ESP32_H
#define K210_ESP32_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Reset the ESP32, wait for the NINA firmware READY handshake, read
 * the firmware version, join the configured access point, and poll
 * the connection status.  Returns 0 on success, negative on failure.
 */
int k210_esp32_wifi_test(void);

/* Print SPI/FPIOA/GPIO state and the current READY level. */
int k210_esp32_diag(void);

/*
 * Reset the ESP32 and log every READY transition for 10 seconds.
 * Use this when the normal test reports that READY stayed high.
 */
int k210_esp32_ready_probe(void);

/* Enable/disable hex dumps of NINA request frames. */
int k210_esp32_verbose(int on);

/* NINA SET_DEBUG: ESP32 TLS/socket logs on COM6 at 115200. */
int k210_esp32_set_debug(int on);

/* NINA GET_TIME: ESP32 epoch seconds (0 if SNTP is not synced). */
int k210_esp32_get_time(uint32_t *out);/*
 * TCP client over the ESP32 NINA sockets.  The functions are
 * non-blocking at the socket level; tcp_recv() polls AVAIL_DATA_TCP
 * until data arrives or the timeout expires.
 */
int k210_esp32_tcp_open(const char *host, unsigned int port);
int k210_esp32_tcp_open_tls(const char *host, unsigned int port);
int k210_esp32_tcp_send(const void *data, unsigned int len);
int k210_esp32_tcp_avail(void);
int k210_esp32_tcp_recv(void *buf, unsigned int max, unsigned int timeout_ms);
int k210_esp32_tcp_close(void);

/* HTTPS GET test (TLS via the ESP32 NINA mbedTLS stack). */
int k210_esp32_https_test(void);
int k210_esp32_https_test_host(const char *host);

/* Pulse ESP32 EN without any NINA traffic (ROM boot log on COM6). */
void k210_esp32_reset(void);

/*
 * Release the ESP32 EN/CS pins to high impedance so an external
 * esptool on COM6 can drive the auto-reset circuit.
 */
void k210_esp32_release(void);

/* HTTP GET example.com:80 and print the first response line. */
int k210_esp32_http_test(void);

/* Read a plain HTTP MP3 stream for 5 s and print the throughput. */
int k210_esp32_stream_test(void);

/* Read an HTTPS MP3 stream for 5 s (NINA TLS data path). */
int k210_esp32_stream_test_tls(void);

#ifdef __cplusplus
}
#endif

#endif /* K210_ESP32_H */
