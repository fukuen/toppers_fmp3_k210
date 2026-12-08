/*
 * K210 ESP32 WiFi bridge (Maixduino)
 *
 * The Maixduino carries an ESP32 running the Arduino NINA-W102
 * firmware.  The K210 talks to it over SPI1:
 *
 *   K210 IO27 = SPI1_SCLK  -> ESP32 GPIO18
 *   K210 IO28 = SPI1_D0    -> ESP32 GPIO14 (MOSI)
 *   K210 IO26 = SPI1_D1    <- ESP32 GPIO23 (MISO)
 *   K210 IO25 = GPIOHS10   -> ESP32 GPIO5  (CS, active low)
 *   K210 IO8  = GPIOHS11   -> ESP32 EN     (active high)
 *   K210 IO9  = GPIOHS12   <- ESP32 GPIO25 (READY, active low)
 *
 * The NINA protocol is request/response:
 *
 *   host: wait READY low, CS low, wait READY high, clock the request,
 *         CS high
 *   ESP32: process, then queue the response and drive READY low
 *   host: wait READY low, CS low, wait READY high, clock the response,
 *         CS high
 *
 * READY is high while the ESP32 boots or is busy.  The ESP32 needs
 * several hundred milliseconds after EN rises; FMP3 dly_tsk() is in
 * microseconds, so all waits below go through esp32_delay_ms().
 */
#include <stdint.h>
#include <sil.h>
#include <kernel.h>
#include <t_syslog.h>
#include "k210_esp32.h"
#include "k210_gpio.h"

#define K210_SPI1_BASE      0x53000000UL
#define K210_SYSCTL_BASE    0x50440000UL
#define K210_FPIOA_BASE     0x502B0000UL

#define SPI_CTRLR0          0x00UL
#define SPI_SSIENR          0x08UL
#define SPI_SER             0x10UL
#define SPI_BAUDR           0x14UL
#define SPI_SR              0x28UL
#define SPI_IMR             0x2CUL
#define SPI_DMACR           0x4CUL
#define SPI_DR              0x60UL
#define SPI_SPI_CTRLR0      0xF4UL
#define SPI_ENDIAN          0x118UL

#define SPI_SR_TFNF         (1UL << 1)
#define SPI_SR_RFNE         (1UL << 3)

#define ESP32_CS_PIN        25U
#define ESP32_EN_PIN        8U
#define ESP32_RDY_PIN       9U
#define ESP32_CS_CH         10U
#define ESP32_EN_CH         11U
#define ESP32_RDY_CH        12U

/*
 * WiFi credentials are not stored in the repository.  Copy
 * k210_wifi_config.h.example to k210_wifi_config.h and fill in your
 * SSID/password, or override the macros on the compiler command line.
 */
#if defined(__has_include)
#if __has_include("k210_wifi_config.h")
#include "k210_wifi_config.h"
#endif
#endif
#ifndef K210_WIFI_SSID
#define K210_WIFI_SSID      "YOUR_SSID"
#endif
#ifndef K210_WIFI_PASS
#define K210_WIFI_PASS      "YOUR_PASSWORD"
#endif

#define ESP32_START_CMD     0xE0U
#define ESP32_END_CMD       0xEEU
#define ESP32_ERR_CMD       0xEFU
#define ESP32_REPLY_FLAG    0x80U

#define ESP32_CMD_SET_NET           0x10U
#define ESP32_CMD_SET_PASSPHRASE    0x11U
#define ESP32_CMD_SET_POWER_MODE    0x17U
#define ESP32_CMD_GET_CONN_STATUS   0x20U
#define ESP32_CMD_GET_IPADDR        0x21U
#define ESP32_CMD_GET_CURR_RSSI     0x25U
#define ESP32_CMD_SET_DEBUG         0x1AU
#define ESP32_CMD_START_CLIENT_TCP  0x2DU
#define ESP32_CMD_STOP_CLIENT_TCP   0x2EU
#define ESP32_CMD_GET_CLIENT_STATE_TCP 0x2FU
#define ESP32_CMD_AVAIL_DATA_TCP    0x2BU
#define ESP32_CMD_REQ_HOST_BY_NAME  0x34U
#define ESP32_CMD_GET_HOST_BY_NAME  0x35U
#define ESP32_CMD_GET_FW_VERSION    0x37U
#define ESP32_CMD_GET_TIME          0x3BU
#define ESP32_CMD_GET_SOCKET        0x3FU
#define ESP32_CMD_SEND_DATA_TCP     0x44U
#define ESP32_CMD_GET_DATABUF_TCP   0x45U

#define ESP32_WL_CONNECTED         3U
#define ESP32_SOCKET_ESTABLISHED   4U

#define ESP32_PKT_MAX       4096U
#define ESP32_TCP_MAX       3800U
#define ESP32_MAX_PARAMS    5U

/* esp32_exec() flags. */
#define ESP32_F_PARAM_LEN16 (1U << 0)
#define ESP32_F_RESP_LEN16  (1U << 1)

typedef struct {
    const uint8_t *data;
    uint16_t       len;
} ESP32_PARAM;

typedef struct {
    uint8_t *data;
    uint16_t cap;
    uint16_t len;
} ESP32_RESP;

static uint8_t esp32_tx[ESP32_PKT_MAX];
static uint8_t esp32_fw[48];
static int esp32_verbose;
static int esp32_wifi_connected;
static uint8_t esp32_tcp_socket = 0xFFU;

/* ------------------------------------------------------------------ */
/* Register helpers                                                   */
/* ------------------------------------------------------------------ */
static uint32_t
spi_read(uint32_t off)
{
    return sil_rew_mem((uint32_t *)(K210_SPI1_BASE + off));
}

static void
spi_write(uint32_t off, uint32_t value)
{
    sil_wrw_mem((uint32_t *)(K210_SPI1_BASE + off), value);
}

static uint32_t
sysctl_read(uint32_t off)
{
    return sil_rew_mem((uint32_t *)(K210_SYSCTL_BASE + off));
}

static void
sysctl_write(uint32_t off, uint32_t value)
{
    sil_wrw_mem((uint32_t *)(K210_SYSCTL_BASE + off), value);
}

static void
fpioa_set(uint32_t pin, uint32_t cfg)
{
    sil_wrw_mem((uint32_t *)(K210_FPIOA_BASE + pin * 4UL), cfg);
}

static uint32_t
fpioa_get(uint32_t pin)
{
    return sil_rew_mem((uint32_t *)(K210_FPIOA_BASE + pin * 4UL));
}

/*
 * FMP3 SYSTIM is in microseconds on this port.  Do not pass a
 * millisecond value straight to dly_tsk().
 */
static void
esp32_delay_ms(uint32_t ms)
{
    dly_tsk(ms * 1000U);
}

static void
esp32_delay_us(uint32_t us)
{
    dly_tsk(us);
}

static uint32_t
esp32_strlen(const char *s)
{
    uint32_t n = 0U;

    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static void
esp32_dump(const char *tag, const uint8_t *buf, uint32_t n)
{
    uint32_t i;

    syslog(LOG_NOTICE, "ESP32 %s n=%u", tag, (unsigned int)n);
    for (i = 0U; i < n && i < 32U; i += 4U) {
        syslog(LOG_NOTICE, "ESP32 %s %02x %02x %02x %02x",
               tag,
               (unsigned int)((i + 0U < n) ? buf[i + 0U] : 0U),
               (unsigned int)((i + 1U < n) ? buf[i + 1U] : 0U),
               (unsigned int)((i + 2U < n) ? buf[i + 2U] : 0U),
               (unsigned int)((i + 3U < n) ? buf[i + 3U] : 0U));
    }
}

/* ------------------------------------------------------------------ */
/* SPI and GPIO                                                       */
/* ------------------------------------------------------------------ */
static void
esp32_spi_init(void)
{
    /* APB2, SPI1 and FPIOA clocks. */
    sysctl_write(0x28UL, sysctl_read(0x28UL) | (1UL << 5));
    sysctl_write(0x2CUL, sysctl_read(0x2CUL)
                 | (1UL << 7) | (1UL << 20));
    /* SPI1 clock threshold = 0 -> PLL0 / 2 (about 195 MHz). */
    sysctl_write(0x3CUL, sysctl_read(0x3CUL) & ~(0xFFUL << 8));

    /* SPI1 pins, same routing as the SD card. */
    fpioa_set(27U, 83UL | (0xFUL << 8) | (1UL << 12));       /* SCLK */
    fpioa_set(28U, 70UL | (0xFUL << 8) | (1UL << 12)
               | (1UL << 13) | (1UL << 20) | (1UL << 21) | (1UL << 23));
    fpioa_set(26U, 71UL | (0xFUL << 8) | (1UL << 12)
               | (1UL << 13) | (1UL << 20) | (1UL << 21) | (1UL << 23));

    spi_write(SPI_SSIENR, 0U);
    spi_write(SPI_IMR, 0U);
    spi_write(SPI_DMACR, 0U);
    spi_write(SPI_SER, 0U);
    spi_write(SPI_CTRLR0, (0UL << 6) | (0UL << 21) | (7UL << 16));
    spi_write(SPI_SPI_CTRLR0, 0U);
    spi_write(SPI_ENDIAN, 0U);
    /*
     * SPI1 = PLL0/2 = about 195 MHz.  43 gives ~4.5 MHz, which is
     * the reliable value on this board; 9 MHz produced corrupted
     * MISO data on the Maixduino wiring.
     */
    spi_write(SPI_BAUDR, 43U);
    spi_write(SPI_SSIENR, 1U);
}

static void
esp32_cs_assert(void)
{
    k210_gpiohs_write(ESP32_CS_CH, 0);
}

static void
esp32_cs_release(void)
{
    k210_gpiohs_write(ESP32_CS_CH, 1);
}

static void
esp32_en_write(int on)
{
    k210_gpiohs_write(ESP32_EN_CH, on ? 1 : 0);
}

static int
esp32_rdy_level(void)
{
    return k210_gpiohs_read(ESP32_RDY_CH);
}

static uint8_t
esp32_spi_xfer(uint8_t data)
{
    uint32_t timeout = 1000000UL;

    while ((spi_read(SPI_SR) & SPI_SR_TFNF) == 0U) {
        if (--timeout == 0UL) {
            return 0xFFU;
        }
    }
    spi_write(SPI_DR, (uint32_t)data);

    timeout = 1000000UL;
    while ((spi_read(SPI_SR) & SPI_SR_RFNE) == 0U) {
        if (--timeout == 0UL) {
            return 0xFFU;
        }
    }
    return (uint8_t)(spi_read(SPI_DR) & 0xFFU);
}

static void
esp32_spi_transfer(const uint8_t *tx, uint8_t *rx, uint32_t len)
{
    uint32_t i;

    /*
     * SS0 is not routed (IO25 is a GPIO chip select), but the
     * DesignWare SSI only shifts when a slave select bit is set.
     */
    spi_write(SPI_SER, 1U);
    for (i = 0U; i < len; i++) {
        uint8_t out = (tx != 0) ? tx[i] : 0xFFU;
        uint8_t in = esp32_spi_xfer(out);
        if (rx != 0) {
            rx[i] = in;
        }
    }
    spi_write(SPI_SER, 0U);
}

/*
 * Wait until READY is at the requested level.
 * Returns 0 on success, -1 on timeout.
 */
static int
esp32_wait_ready(int level, uint32_t timeout_ms, uint32_t *elapsed_ms)
{
    uint32_t t;

    for (t = 0U; t < timeout_ms; t++) {
        if (esp32_rdy_level() == level) {
            if (elapsed_ms != 0) {
                *elapsed_ms = t;
            }
            return 0;
        }
        esp32_delay_ms(1U);
    }
    if (elapsed_ms != 0) {
        *elapsed_ms = timeout_ms;
    }
    return -1;
}

static void
esp32_hw_reset(void)
{
    esp32_cs_release();
    esp32_en_write(1);
    esp32_delay_ms(10U);

    /* EN low for 500 ms, then release and allow the NINA boot. */
    esp32_en_write(0);
    esp32_delay_ms(500U);
    esp32_en_write(1);
}

static int
esp32_hw_init(void)
{
    k210_gpio_init();
    k210_gpiohs_config_pin(ESP32_CS_PIN, ESP32_CS_CH, 1, 0);
    k210_gpiohs_config_pin(ESP32_EN_PIN, ESP32_EN_CH, 1, 0);
    k210_gpiohs_config_pin(ESP32_RDY_PIN, ESP32_RDY_CH, 0, 1);

    esp32_cs_release();
    esp32_en_write(1);

    esp32_spi_init();
    esp32_hw_reset();
    return 0;
}

/* ------------------------------------------------------------------ */
/* NINA command layer                                                 */
/* ------------------------------------------------------------------ */
/*
 * Execute one NINA command.
 *
 * params/nparams describe the request parameters.  resps/nresps
 * describe the buffers for the response parameters; the ESP32 decides
 * how many parameters it returns, and the caller may pass fewer
 * buffers than that (extra parameters are discarded).
 */
static int
esp32_exec(uint8_t cmd, const ESP32_PARAM *params, uint32_t nparams,
           ESP32_RESP *resps, uint32_t nresps, uint32_t timeout_ms,
           uint32_t flags)
{
    uint32_t n = 0U;
    uint32_t i;
    uint32_t elapsed = 0U;
    uint8_t rcmd;
    uint8_t rparams;
    uint16_t rlen;
    uint8_t b;
    uint8_t raw[32];

    if (nparams > ESP32_MAX_PARAMS) {
        return -1;
    }

    /* Check the maximum packet size before writing into esp32_tx. */
    {
        uint32_t need = 3U + 1U;        /* START, cmd, nparams, END */
        for (i = 0U; i < nparams; i++) {
            need += ((flags & ESP32_F_PARAM_LEN16) != 0U) ? 2U : 1U;
            need += params[i].len;
        }
        need = (need + 3U) & ~3U;
        if (need > sizeof(esp32_tx)) {
            return -1;
        }
    }

    esp32_tx[n++] = ESP32_START_CMD;
    esp32_tx[n++] = (uint8_t)(cmd & ~ESP32_REPLY_FLAG);
    esp32_tx[n++] = (uint8_t)nparams;
    for (i = 0U; i < nparams; i++) {
        if ((flags & ESP32_F_PARAM_LEN16) != 0U) {
            if (params[i].len > 0xFFFFU) {
                return -1;
            }
            esp32_tx[n++] = (uint8_t)(params[i].len >> 8);
            esp32_tx[n++] = (uint8_t)(params[i].len & 0xFFU);
        }
        else {
            if (params[i].len > 0xFFU) {
                return -1;
            }
            esp32_tx[n++] = (uint8_t)params[i].len;
        }
        for (uint32_t k = 0U; k < params[i].len; k++) {
            esp32_tx[n++] = params[i].data[k];
        }
    }
    esp32_tx[n++] = ESP32_END_CMD;
    while ((n & 3U) != 0U) {
        esp32_tx[n++] = 0U;
    }
    if (n > sizeof(esp32_tx)) {
        return -1;
    }
    if (esp32_verbose) {
        esp32_dump("tx", esp32_tx, n);
    }

    /* Request: READY low -> CS low -> READY high -> clock. */
    if (esp32_wait_ready(0, 10000U, &elapsed) != 0) {
        syslog(LOG_ERROR, "ESP32 cmd %02x: READY never low (req)",
               (unsigned int)cmd);
        return -2;
    }
    esp32_cs_assert();
    esp32_delay_us(10U);
    if (esp32_wait_ready(1, 1000U, &elapsed) != 0) {
        esp32_cs_release();
        syslog(LOG_ERROR, "ESP32 cmd %02x: READY never high (req)",
               (unsigned int)cmd);
        return -3;
    }
    esp32_spi_transfer(esp32_tx, 0, n);
    esp32_cs_release();

    /* Response: READY low -> CS low -> READY high -> clock. */
    if (esp32_wait_ready(0, timeout_ms, &elapsed) != 0) {
        syslog(LOG_ERROR, "ESP32 cmd %02x: READY never low (resp %u ms)",
               (unsigned int)cmd, (unsigned int)timeout_ms);
        return -4;
    }
    esp32_cs_assert();
    esp32_delay_us(10U);
    if (esp32_wait_ready(1, 1000U, &elapsed) != 0) {
        esp32_cs_release();
        syslog(LOG_ERROR, "ESP32 cmd %02x: READY never high (resp)",
               (unsigned int)cmd);
        return -5;
    }

    /*
     * Keep SS0 selected for the whole response.  Without SER the
     * DesignWare SSI does not shift and MISO reads back as 0xFF.
     */
    spi_write(SPI_SER, 1U);

    /*
     * The response starts with START, so read a few bytes if the
     * first one is delayed.  A well-behaved NINA firmware answers
     * immediately.
     */
    n = 0U;
    for (i = 0U; i < 8U; i++) {
        b = esp32_spi_xfer(0xFFU);
        raw[n++] = b;
        if (b == ESP32_START_CMD) {
            break;
        }
        if (b == ESP32_ERR_CMD) {
            spi_write(SPI_SER, 0U);
            esp32_cs_release();
            syslog(LOG_ERROR, "ESP32 cmd %02x: ERR response",
                   (unsigned int)cmd);
            return -6;
        }
    }
    if (b != ESP32_START_CMD) {
        spi_write(SPI_SER, 0U);
        esp32_cs_release();
        esp32_dump("bad-start", raw, n);
        return -7;
    }

    rcmd = esp32_spi_xfer(0xFFU);
    if (rcmd != (uint8_t)(cmd | ESP32_REPLY_FLAG)) {
        spi_write(SPI_SER, 0U);
        esp32_cs_release();
        syslog(LOG_ERROR, "ESP32 cmd %02x: reply cmd %02x",
               (unsigned int)cmd, (unsigned int)rcmd);
        return -8;
    }

    rparams = esp32_spi_xfer(0xFFU);
    for (i = 0U; i < rparams; i++) {
        if ((flags & ESP32_F_RESP_LEN16) != 0U) {
            uint8_t hi = esp32_spi_xfer(0xFFU);
            uint8_t lo = esp32_spi_xfer(0xFFU);
            rlen = (uint16_t)(((uint16_t)hi << 8) | (uint16_t)lo);
        }
        else {
            rlen = esp32_spi_xfer(0xFFU);
        }
        if (i < nresps && resps[i].data != 0) {
            uint16_t copy = (rlen < resps[i].cap) ? rlen : resps[i].cap;
            uint16_t k;
            for (k = 0U; k < copy; k++) {
                resps[i].data[k] = esp32_spi_xfer(0xFFU);
            }
            for (; k < rlen; k++) {
                (void)esp32_spi_xfer(0xFFU);
            }
            resps[i].len = copy;
        }
        else {
            for (uint16_t k = 0U; k < rlen; k++) {
                (void)esp32_spi_xfer(0xFFU);
            }
        }
    }

    b = esp32_spi_xfer(0xFFU);
    spi_write(SPI_SER, 0U);
    esp32_cs_release();
    if (b != ESP32_END_CMD) {
        syslog(LOG_ERROR, "ESP32 cmd %02x: bad end %02x",
               (unsigned int)cmd, (unsigned int)b);
        return -9;
    }
    return 0;
}

static int
esp32_get_fw_version(void)
{
    ESP32_RESP r;

    esp32_fw[0] = '\0';
    r.data = esp32_fw;
    r.cap = sizeof(esp32_fw) - 1U;
    r.len = 0U;
    if (esp32_exec(ESP32_CMD_GET_FW_VERSION, 0, 0U, &r, 1U, 5000U, 0U) != 0) {
        return -1;
    }
    esp32_fw[r.len] = '\0';
    return 0;
}

static int
esp32_get_status(uint8_t *status)
{
    ESP32_RESP r;

    r.data = status;
    r.cap = 1U;
    r.len = 0U;
    if (esp32_exec(ESP32_CMD_GET_CONN_STATUS, 0, 0U, &r, 1U, 5000U, 0U) != 0) {
        return -1;
    }
    return (r.len == 1U) ? 0 : -1;
}

static int
esp32_get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4])
{
    ESP32_RESP r[3];

    r[0].data = ip;
    r[0].cap = 4U;
    r[0].len = 0U;
    r[1].data = mask;
    r[1].cap = 4U;
    r[1].len = 0U;
    r[2].data = gw;
    r[2].cap = 4U;
    r[2].len = 0U;
    if (esp32_exec(ESP32_CMD_GET_IPADDR, 0, 0U, r, 3U, 5000U, 0U) != 0) {
        return -1;
    }
    if (r[0].len != 4U || r[1].len != 4U || r[2].len != 4U) {
        return -1;
    }
    return 0;
}

static int
esp32_get_rssi(int *rssi)
{
    ESP32_RESP r;
    uint8_t value[4];

    r.data = value;
    r.cap = 4U;
    r.len = 0U;
    if (esp32_exec(ESP32_CMD_GET_CURR_RSSI, 0, 0U, &r, 1U, 5000U, 0U) != 0
            || r.len != 4U) {
        return -1;
    }
    *rssi = (int)((uint32_t)value[0]
                  | ((uint32_t)value[1] << 8)
                  | ((uint32_t)value[2] << 16)
                  | ((uint32_t)value[3] << 24));
    return 0;
}

static void
esp32_set_power_mode(uint8_t mode)
{
    ESP32_PARAM param;
    ESP32_RESP r;
    uint8_t status = 0U;

    param.data = &mode;
    param.len = 1U;
    r.data = &status;
    r.cap = 1U;
    r.len = 0U;
    if (esp32_exec(ESP32_CMD_SET_POWER_MODE, &param, 1U, &r, 1U,
                   5000U, 0U) != 0 || r.len != 1U || status != 1U) {
        syslog(LOG_WARNING, "ESP32 power mode set failed");
    }
    else {
        syslog(LOG_NOTICE, "ESP32 low power mode=%u", (unsigned int)mode);
    }
}

/*
 * NINA SET_DEBUG (0x1A).  With debug on, the NINA firmware muxes
 * ESP32 UART0 back to GPIO1/GPIO3 and prints TLS and socket diagnostics
 * at 115200 on the second FT2232 channel (COM6).
 */
int
k210_esp32_set_debug(int on)
{
    ESP32_PARAM param;
    ESP32_RESP r;
    uint8_t mode = on ? 1U : 0U;
    uint8_t status = 0U;
    int rn;

    param.data = &mode;
    param.len = 1U;
    r.data = &status;
    r.cap = 1U;
    r.len = 0U;
    rn = esp32_exec(ESP32_CMD_SET_DEBUG, &param, 1U, &r, 1U, 5000U, 0U);
    if (rn != 0 || r.len != 1U || status != 1U) {
        syslog(LOG_ERROR, "ESP32 debug set failed (%d)", rn);
        return -1;
    }
    syslog(LOG_NOTICE, "ESP32 debug=%u (log on COM6 115200)", (unsigned int)mode);
    return 0;
}

/*
 * NINA GET_TIME (0x3B).  Returns the ESP32 epoch time (0 if SNTP has
 * not synchronised, i.e. before 2000-01-01).
 */
int
k210_esp32_get_time(uint32_t *out)
{
    ESP32_RESP r;
    uint8_t buf[4];
    uint32_t t;
    int rn;

    r.data = buf;
    r.cap = 4U;
    r.len = 0U;
    rn = esp32_exec(ESP32_CMD_GET_TIME, 0, 0U, &r, 1U, 5000U, 0U);
    if (rn != 0 || r.len != 4U) {
        return -1;
    }
    t = (uint32_t)buf[0]
        | ((uint32_t)buf[1] << 8)
        | ((uint32_t)buf[2] << 16)
        | ((uint32_t)buf[3] << 24);
    if (out != 0) {
        *out = t;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Public tests                                                       */
/* ------------------------------------------------------------------ */
int
k210_esp32_wifi_test(void)
{
    ESP32_PARAM params[2];
    ESP32_RESP resp;
    uint8_t status;
    uint32_t elapsed = 0U;
    int r;

    esp32_hw_init();

    syslog(LOG_NOTICE, "ESP32 RDY before boot wait=%d", esp32_rdy_level());
    if (esp32_wait_ready(0, 10000U, &elapsed) != 0) {
        syslog(LOG_ERROR,
               "ESP32 not ready: RDY stayed HIGH for 10 s after reset");
        syslog(LOG_ERROR,
               "Check NINA firmware (ESP32 USB serial) and IO8/IO9 wiring");
        return -1;
    }
    syslog(LOG_NOTICE, "ESP32 ready after %u ms", (unsigned int)elapsed);

    if (esp32_get_fw_version() != 0) {
        syslog(LOG_WARNING, "ESP32 NINA response error; resetting");
        esp32_hw_init();
        if (esp32_wait_ready(0, 10000U, &elapsed) != 0
                || esp32_get_fw_version() != 0) {
            syslog(LOG_ERROR, "ESP32 firmware version request failed");
            return -2;
        }
    }
    syslog(LOG_NOTICE, "ESP32 firmware=%s", esp32_fw);

    params[0].data = (const uint8_t *)K210_WIFI_SSID;
    params[0].len = (uint16_t)esp32_strlen(K210_WIFI_SSID);
    params[1].data = (const uint8_t *)K210_WIFI_PASS;
    params[1].len = (uint16_t)esp32_strlen(K210_WIFI_PASS);
    resp.data = &status;
    resp.cap = 1U;
    resp.len = 0U;

    syslog(LOG_NOTICE, "ESP32 joining WiFi...");
    r = esp32_exec(ESP32_CMD_SET_PASSPHRASE, params, 2U, &resp, 1U, 30000U, 0U);
    if (r != 0 || resp.len != 1U || status != 1U) {
        syslog(LOG_ERROR, "ESP32 set passphrase failed (r=%d status=%d)",
               r, (resp.len == 1U) ? status : -1);
        return -3;
    }

    for (int i = 0; i < 20; i++) {
        if (esp32_get_status(&status) != 0) {
            syslog(LOG_ERROR, "ESP32 status request failed");
            return -4;
        }
        syslog(LOG_NOTICE, "ESP32 WiFi status=%u", (unsigned int)status);
        if (status == ESP32_WL_CONNECTED) {
            uint8_t ip[4];
            uint8_t mask[4];
            uint8_t gw[4];

            syslog(LOG_NOTICE, "ESP32 WiFi connected");
            if (esp32_get_ip(ip, mask, gw) == 0) {
                syslog(LOG_NOTICE, "ESP32 WiFi IP=%u.%u.%u.%u",
                       (unsigned int)ip[0], (unsigned int)ip[1],
                       (unsigned int)ip[2], (unsigned int)ip[3]);
                syslog(LOG_NOTICE, "ESP32 WiFi GW=%u.%u.%u.%u",
                       (unsigned int)gw[0], (unsigned int)gw[1],
                       (unsigned int)gw[2], (unsigned int)gw[3]);
                syslog(LOG_NOTICE, "ESP32 WiFi mask=%u.%u.%u.%u",
                       (unsigned int)mask[0], (unsigned int)mask[1],
                       (unsigned int)mask[2], (unsigned int)mask[3]);
            }
            else {
                syslog(LOG_WARNING, "ESP32 IP address request failed");
            }
            {
                int rssi;
                if (esp32_get_rssi(&rssi) == 0) {
                    syslog(LOG_NOTICE, "ESP32 WiFi RSSI=%d dBm", rssi);
                }
            }
            esp32_set_power_mode(0U);
            esp32_wifi_connected = 1;
            return 0;
        }
        esp32_delay_ms(1000U);
    }
    return -5;
}

/* ------------------------------------------------------------------ */
/* TCP client (NINA sockets)                                          */
/* ------------------------------------------------------------------ */
static int
esp32_tcp_start(const char *host, unsigned int port, uint8_t type,
                int resolve)
{
    ESP32_PARAM params[5];
    ESP32_RESP r;
    uint8_t socket = 0xFFU;
    uint8_t dest[4] = { 0U, 0U, 0U, 0U };
    uint8_t port_be[2];
    uint8_t status = 0U;
    uint32_t host_len;
    uint32_t nparams;
    int rn;

    if (!esp32_wifi_connected) {
        if (k210_esp32_wifi_test() != 0) {
            return -1;
        }
    }
    if (esp32_tcp_socket != 0xFFU) {
        (void)k210_esp32_tcp_close();
    }

    r.data = &socket;
    r.cap = 1U;
    r.len = 0U;
    if (esp32_exec(ESP32_CMD_GET_SOCKET, 0, 0U, &r, 1U, 5000U, 0U) != 0
            || r.len != 1U || socket == 0xFFU) {
        syslog(LOG_ERROR, "ESP32 no free TCP socket");
        return -2;
    }

    host_len = esp32_strlen(host);
    if (host_len == 0U || host_len > 200U) {
        return -3;
    }

    if (resolve) {
        /* Plain TCP: resolve to an IPv4 address on the ESP32. */
        params[0].data = (const uint8_t *)host;
        params[0].len = (uint16_t)host_len;
        r.data = &status;
        r.cap = 1U;
        r.len = 0U;
        if (esp32_exec(ESP32_CMD_REQ_HOST_BY_NAME, params, 1U, &r, 1U,
                       15000U, 0U) != 0
                || r.len != 1U || status != 1U) {
            syslog(LOG_ERROR, "ESP32 DNS failed for %s", host);
            return -4;
        }
        r.data = dest;
        r.cap = 4U;
        r.len = 0U;
        if (esp32_exec(ESP32_CMD_GET_HOST_BY_NAME, 0, 0U, &r, 1U,
                       5000U, 0U) != 0 || r.len != 4U) {
            syslog(LOG_ERROR, "ESP32 DNS address failed");
            return -5;
        }
        syslog(LOG_NOTICE, "ESP32 DNS %s=%u.%u.%u.%u", host,
               (unsigned int)dest[0], (unsigned int)dest[1],
               (unsigned int)dest[2], (unsigned int)dest[3]);
    }

    port_be[0] = (uint8_t)(port >> 8);
    port_be[1] = (uint8_t)(port & 0xFFU);

    if (resolve) {
        /* 4-parameter IP form. */
        params[0].data = dest;
        params[0].len = 4U;
        params[1].data = port_be;
        params[1].len = 2U;
        params[2].data = &socket;
        params[2].len = 1U;
        params[3].data = &type;
        params[3].len = 1U;
        nparams = 4U;
    }
    else {
        /*
         * 5-parameter hostname form.  TLS (type 2) needs the
         * hostname for SNI and certificate CN verification; the
         * ESP32 mbedTLS stack resolves it with mbedtls_net_connect.
         */
        params[0].data = (const uint8_t *)host;
        params[0].len = (uint16_t)host_len;
        params[1].data = dest;
        params[1].len = 4U;
        params[2].data = port_be;
        params[2].len = 2U;
        params[3].data = &socket;
        params[3].len = 1U;
        params[4].data = &type;
        params[4].len = 1U;
        nparams = 5U;
    }
    r.data = &status;
    r.cap = 1U;
    r.len = 0U;

    syslog(LOG_NOTICE, "ESP32 %s connect %s:%u socket=%u",
           (type == 2U) ? "TLS" : "TCP", host, port,
           (unsigned int)socket);
    rn = esp32_exec(ESP32_CMD_START_CLIENT_TCP, params, nparams, &r, 1U,
                    (type == 2U) ? 150000U : 30000U, 0U);
    if (rn != 0) {
        syslog(LOG_ERROR, "ESP32 TCP start failed (%d)", rn);
        return -6;
    }
    if (r.len != 1U || status != 1U) {
        syslog(LOG_ERROR, "ESP32 TCP connect rejected");
        return -7;
    }

    /* Wait for the socket to reach ESTABLISHED. */
    for (int i = 0; i < 30; i++) {
        ESP32_PARAM sp;
        ESP32_RESP sr;
        uint8_t state = 0U;

        sp.data = &socket;
        sp.len = 1U;
        sr.data = &state;
        sr.cap = 1U;
        sr.len = 0U;
        if (esp32_exec(ESP32_CMD_GET_CLIENT_STATE_TCP, &sp, 1U, &sr, 1U,
                       5000U, 0U) == 0 && sr.len == 1U) {
            if (state == ESP32_SOCKET_ESTABLISHED) {
                esp32_tcp_socket = socket;
                syslog(LOG_NOTICE, "ESP32 %s established socket=%u",
                       (type == 2U) ? "TLS" : "TCP",
                       (unsigned int)socket);
                return 0;
            }
            if (state == 0U && i > 0) {
                break;
            }
        }
        esp32_delay_ms(100U);
    }
    syslog(LOG_ERROR, "ESP32 TCP connect timeout");
    return -8;
}

int
k210_esp32_tcp_open(const char *host, unsigned int port)
{
    return esp32_tcp_start(host, port, 0U, 1);
}

int
k210_esp32_tcp_open_tls(const char *host, unsigned int port)
{
    return esp32_tcp_start(host, port, 2U, 0);
}

/*
 * Pulse EN without talking NINA.  The ESP32 ROM boot log is printed
 * on its own UART (COM6 on the Maixduino FT2232 channel B).
 */
void
k210_esp32_reset(void)
{
    k210_gpio_init();
    k210_gpiohs_config_pin(ESP32_CS_PIN, ESP32_CS_CH, 1, 1);
    k210_gpiohs_config_pin(ESP32_EN_PIN, ESP32_EN_CH, 1, 1);
    esp32_en_write(0);
    esp32_delay_ms(100U);
    esp32_en_write(1);
}

/*
 * Hand EN and CS back to the FT2232 auto-reset circuit.  FPIOA still
 * routes IO8/IO25 to GPIOHS11/10, but as inputs they no longer drive
 * the ESP32.  CS is pulled up so the NINA slave stays deselected.
 */
void
k210_esp32_release(void)
{
    k210_gpio_init();
    k210_gpiohs_config_pin(ESP32_EN_PIN, ESP32_EN_CH, 0, 0);
    k210_gpiohs_config_pin(ESP32_CS_PIN, ESP32_CS_CH, 0, 1);
    k210_gpiohs_config_pin(ESP32_RDY_PIN, ESP32_RDY_CH, 0, 1);
    syslog(LOG_NOTICE, "ESP32 EN/CS released for external flashing");
}

int
k210_esp32_tcp_send(const void *data, unsigned int len)
{
    ESP32_PARAM params[2];
    ESP32_RESP r;
    uint8_t socket = esp32_tcp_socket;
    uint8_t written[2];
    const uint8_t *p = (const uint8_t *)data;

    if (socket == 0xFFU) {
        return -1;
    }
    if (len > ESP32_TCP_MAX) {
        len = ESP32_TCP_MAX;
    }
    params[0].data = &socket;
    params[0].len = 1U;
    params[1].data = p;
    params[1].len = (uint16_t)len;
    r.data = written;
    r.cap = 2U;
    r.len = 0U;

    if (esp32_exec(ESP32_CMD_SEND_DATA_TCP, params, 2U, &r, 1U,
                   10000U, ESP32_F_PARAM_LEN16) != 0) {
        return -2;
    }
    if (r.len != 2U) {
        return -3;
    }
    return (int)((unsigned int)written[0]
                 | ((unsigned int)written[1] << 8));
}

int
k210_esp32_tcp_avail(void)
{
    ESP32_PARAM param;
    ESP32_RESP r;
    uint8_t socket = esp32_tcp_socket;
    uint8_t value[2];

    if (socket == 0xFFU) {
        return -1;
    }
    param.data = &socket;
    param.len = 1U;
    r.data = value;
    r.cap = 2U;
    r.len = 0U;
    if (esp32_exec(ESP32_CMD_AVAIL_DATA_TCP, &param, 1U, &r, 1U,
                   5000U, 0U) != 0 || r.len != 2U) {
        return -1;
    }
    return (int)((unsigned int)value[0]
                 | ((unsigned int)value[1] << 8));
}

int
k210_esp32_tcp_recv(void *buf, unsigned int max, unsigned int timeout_ms)
{
    ESP32_PARAM params[2];
    ESP32_RESP r;
    uint8_t socket = esp32_tcp_socket;
    uint8_t size_le[2];
    uint32_t waited = 0U;

    if (socket == 0xFFU || max == 0U) {
        return -1;
    }
    if (max > ESP32_TCP_MAX) {
        max = ESP32_TCP_MAX;
    }

    /*
     * GET_DATABUF_TCP already returns 0 when the socket has no data,
     * so there is no need for a separate AVAIL_DATA_TCP round trip.
     * Read the whole available chunk in one NINA transaction.
     */
    for (;;) {
        size_le[0] = (uint8_t)(max & 0xFFU);
        size_le[1] = (uint8_t)((max >> 8) & 0xFFU);

        params[0].data = &socket;
        params[0].len = 1U;
        params[1].data = size_le;
        params[1].len = 2U;
        r.data = (uint8_t *)buf;
        r.cap = (uint16_t)max;
        r.len = 0U;

        if (esp32_exec(ESP32_CMD_GET_DATABUF_TCP, params, 2U, &r, 1U,
                       5000U, ESP32_F_PARAM_LEN16
                       | ESP32_F_RESP_LEN16) != 0) {
            return -2;
        }
        if (r.len > 0U) {
            return (int)r.len;
        }
        if (waited >= timeout_ms) {
            return 0;
        }
        esp32_delay_ms(2U);
        waited += 2U;
    }
}

int
k210_esp32_tcp_close(void)
{
    ESP32_PARAM param;
    ESP32_RESP r;
    uint8_t socket = esp32_tcp_socket;
    uint8_t status = 0U;

    if (socket == 0xFFU) {
        return 0;
    }
    param.data = &socket;
    param.len = 1U;
    r.data = &status;
    r.cap = 1U;
    r.len = 0U;
    (void)esp32_exec(ESP32_CMD_STOP_CLIENT_TCP, &param, 1U, &r, 1U,
                     5000U, 0U);
    esp32_tcp_socket = 0xFFU;
    return 0;
}

int
k210_esp32_http_test(void)
{
    static const char request[] =
        "GET / HTTP/1.0\r\n"
        "Host: example.com\r\n"
        "Connection: close\r\n"
        "\r\n";
    static char buf[512];
    unsigned int total = 0U;
    int n;
    int i;

    if (k210_esp32_tcp_open("example.com", 80U) != 0) {
        return -1;
    }
    n = k210_esp32_tcp_send(request, sizeof(request) - 1U);
    if (n <= 0) {
        syslog(LOG_ERROR, "ESP32 HTTP send failed (%d)", n);
        (void)k210_esp32_tcp_close();
        return -2;
    }

    while (total < sizeof(buf) - 1U) {
        n = k210_esp32_tcp_recv(buf + total, sizeof(buf) - 1U - total,
                                3000U);
        if (n <= 0) {
            break;
        }
        total += (unsigned int)n;
        for (i = 0; i < (int)total; i++) {
            if (buf[i] == '\r' || buf[i] == '\n') {
                break;
            }
        }
        if (i < (int)total) {
            break;
        }
    }
    (void)k210_esp32_tcp_close();

    if (total == 0U) {
        syslog(LOG_ERROR, "ESP32 HTTP no response");
        return -3;
    }
    for (i = 0; i < (int)total; i++) {
        if (buf[i] == '\r' || buf[i] == '\n') {
            buf[i] = '\0';
            break;
        }
    }
    syslog(LOG_NOTICE, "ESP32 HTTP: %s", buf);
    return 0;
}

/*
 * HTTPS GET test.  The ESP32 NINA firmware performs the TLS handshake
 * and certificate verification with its built-in mbedTLS and the
 * "certs" data partition; the K210 only speaks the NINA TLS socket.
 */
int
k210_esp32_https_test_host(const char *host)
{
    char request[256];
    static char buf[512];
    unsigned int total = 0U;
    unsigned int rl = 0U;
    unsigned int hl;
    int n;
    int i;

    hl = esp32_strlen(host);
    if (hl == 0U || hl > 180U) {
        return -4;
    }
    {
        static const char p1[] = "GET / HTTP/1.0\r\nHost: ";
        static const char p2[] = "\r\nConnection: close\r\n\r\n";
        for (i = 0; i < (int)(sizeof(p1) - 1U); i++) {
            request[rl++] = p1[i];
        }
        for (i = 0; i < (int)hl; i++) {
            request[rl++] = host[i];
        }
        for (i = 0; i < (int)(sizeof(p2) - 1U); i++) {
            request[rl++] = p2[i];
        }
    }

    {
        uint32_t t = 0U;
        if (k210_esp32_get_time(&t) == 0) {
            syslog(LOG_NOTICE, "ESP32 time=%u", (unsigned int)t);
        }
    }

    if (k210_esp32_tcp_open_tls(host, 443U) != 0) {
        syslog(LOG_ERROR, "ESP32 HTTPS TLS connect failed");
        return -1;
    }
    n = k210_esp32_tcp_send(request, rl);
    if (n <= 0) {
        syslog(LOG_ERROR, "ESP32 HTTPS send failed (%d)", n);
        (void)k210_esp32_tcp_close();
        return -2;
    }

    while (total < sizeof(buf) - 1U) {
        n = k210_esp32_tcp_recv(buf + total, sizeof(buf) - 1U - total,
                                10000U);
        if (n <= 0) {
            break;
        }
        total += (unsigned int)n;
        for (i = 0; i < (int)total; i++) {
            if (buf[i] == '\r' || buf[i] == '\n') {
                break;
            }
        }
        if (i < (int)total) {
            break;
        }
    }
    (void)k210_esp32_tcp_close();

    if (total == 0U) {
        syslog(LOG_ERROR, "ESP32 HTTPS no response");
        return -3;
    }
    for (i = 0; i < (int)total; i++) {
        if (buf[i] == '\r' || buf[i] == '\n') {
            buf[i] = '\0';
            break;
        }
    }
    syslog(LOG_NOTICE, "ESP32 HTTPS: %s", buf);
    return 0;
}

int
k210_esp32_https_test(void)
{
    return k210_esp32_https_test_host("www.debian.org");
}

/*
 * Read an HTTP/HTTPS MP3 stream for a few seconds.  This validates the
 * continuous receive path (and the NINA TLS socket for HTTPS).
 */
static int
esp32_stream_test_host(const char *host, unsigned int port,
                       const char *path, int tls)
{
    char request[256];
    static uint8_t buf[3800];
    static char hdr[768];
    unsigned int rl = 0U;
    unsigned int hl;
    unsigned int pl;
    unsigned int hdr_len = 0U;
    unsigned int total = 0U;
    unsigned int header_done = 0U;
    SYSTIM t0;
    SYSTIM t1;
    int n;
    int i;

    hl = esp32_strlen(host);
    pl = esp32_strlen(path);
    if (hl == 0U || hl > 120U || pl == 0U || pl > 100U) {
        return -4;
    }
    {
        static const char p1[] = "GET ";
        static const char p2[] = " HTTP/1.0\r\nHost: ";
        static const char p3[] = "\r\nUser-Agent: K210-FMP3\r\n"
                                 "Connection: close\r\n\r\n";
        for (i = 0; i < (int)(sizeof(p1) - 1U); i++) {
            request[rl++] = p1[i];
        }
        for (i = 0; i < (int)pl; i++) {
            request[rl++] = path[i];
        }
        for (i = 0; i < (int)(sizeof(p2) - 1U); i++) {
            request[rl++] = p2[i];
        }
        for (i = 0; i < (int)hl; i++) {
            request[rl++] = host[i];
        }
        for (i = 0; i < (int)(sizeof(p3) - 1U); i++) {
            request[rl++] = p3[i];
        }
    }

    if ((tls ? k210_esp32_tcp_open_tls(host, port)
             : k210_esp32_tcp_open(host, port)) != 0) {
        return -1;
    }
    n = k210_esp32_tcp_send(request, rl);
    if (n <= 0) {
        syslog(LOG_ERROR, "ESP32 stream send failed (%d)", n);
        (void)k210_esp32_tcp_close();
        return -2;
    }

    syslog(LOG_NOTICE, "ESP32 stream %s%s:%u%s",
           tls ? "TLS " : "", host, port, path);
    (void)get_tim(&t0);
    for (;;) {
        (void)get_tim(&t1);
        if ((t1 - t0) > 5000000ULL || total >= 256U * 1024U) {
            break;
        }
        n = k210_esp32_tcp_recv(buf, sizeof(buf), 1000U);
        if (n <= 0) {
            break;
        }
        if (!header_done) {
            int body_start = 0;

            for (i = 0; i < n; i++) {
                if (hdr_len < sizeof(hdr) - 1U) {
                    hdr[hdr_len++] = (char)buf[i];
                    hdr[hdr_len] = '\0';
                }
                if (hdr_len >= 4U
                        && hdr[hdr_len - 4U] == '\r'
                        && hdr[hdr_len - 3U] == '\n'
                        && hdr[hdr_len - 2U] == '\r'
                        && hdr[hdr_len - 1U] == '\n') {
                    header_done = 1U;
                    body_start = i + 1;
                    break;
                }
            }
            if (header_done) {
                int line_end = 0;
                char line[96];

                while (line_end < (int)hdr_len
                        && hdr[line_end] != '\r'
                        && hdr[line_end] != '\n') {
                    line_end++;
                }
                if (line_end > (int)sizeof(line) - 1) {
                    line_end = (int)sizeof(line) - 1;
                }
                for (i = 0; i < line_end; i++) {
                    line[i] = hdr[i];
                }
                line[line_end] = '\0';
                syslog(LOG_NOTICE, "ESP32 stream header: %s", line);
                syslog(LOG_NOTICE, "ESP32 stream header bytes=%u", hdr_len);
                if (body_start < n) {
                    total += (unsigned int)(n - body_start);
                }
            }
        }
        else {
            total += (unsigned int)n;
        }
    }
    (void)get_tim(&t1);
    (void)k210_esp32_tcp_close();

    if (total == 0U) {
        syslog(LOG_ERROR, "ESP32 stream no audio data");
        return -3;
    }
    if (t1 <= t0) {
        t1 = t0 + 1ULL;
    }
    syslog(LOG_NOTICE, "ESP32 stream bytes=%u time_ms=%u",
           total, (unsigned int)((t1 - t0) / 1000ULL));
    syslog(LOG_NOTICE, "ESP32 stream rate=%u bytes/s",
           (unsigned int)(((uint64_t)total * 1000000ULL) / (t1 - t0)));
    return 0;
}

int
k210_esp32_stream_test(void)
{
    return esp32_stream_test_host("icecast.omroep.nl", 80U,
                                  "/radio1-bb-mp3", 0);
}

int
k210_esp32_stream_test_tls(void)
{
    return esp32_stream_test_host("stream.radioparadise.com", 443U,
                                  "/mp3-128", 1);
}

int
k210_esp32_diag(void)
{
    syslog(LOG_NOTICE, "ESP32 DIAG RDY=%d CS=%d EN=%d",
           esp32_rdy_level(), 1, 1);
    syslog(LOG_NOTICE, "ESP32 DIAG F8=%08x F9=%08x F25=%08x",
           (unsigned int)fpioa_get(ESP32_EN_PIN),
           (unsigned int)fpioa_get(ESP32_RDY_PIN),
           (unsigned int)fpioa_get(ESP32_CS_PIN));
    syslog(LOG_NOTICE, "ESP32 DIAG SPI CTRL=%08x BAUDR=%u SR=%08x",
           (unsigned int)spi_read(SPI_CTRLR0),
           (unsigned int)spi_read(SPI_BAUDR),
           (unsigned int)spi_read(SPI_SR));
    syslog(LOG_NOTICE, "ESP32 DIAG GPIO OE=%08x OUT=%08x IN=%08x",
           (unsigned int)sil_rew_mem((uint32_t *)0x38001008UL),
           (unsigned int)sil_rew_mem((uint32_t *)0x3800100CUL),
           (unsigned int)sil_rew_mem((uint32_t *)0x38001000UL));
    return 0;
}

int
k210_esp32_ready_probe(void)
{
    int last;
    int level;
    int i;

    esp32_hw_init();
    last = esp32_rdy_level();
    syslog(LOG_NOTICE, "ESP32 READY probe start RDY=%d", last);
    for (i = 0; i < 100; i++) {
        esp32_delay_ms(100U);
        level = esp32_rdy_level();
        if (level != last) {
            syslog(LOG_NOTICE, "ESP32 READY %d -> %d at %d ms",
                   last, level, (i + 1) * 100);
            last = level;
        }
    }
    syslog(LOG_NOTICE, "ESP32 READY probe end RDY=%d", last);
    return 0;
}

int
k210_esp32_verbose(int on)
{
    esp32_verbose = on ? 1 : 0;
    return 0;
}
