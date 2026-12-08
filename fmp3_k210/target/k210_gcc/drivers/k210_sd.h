/*
 * K210 SD card SPI driver (Maixduino: SPI1, CS = FPIOA 29)
 */
#ifndef K210_SD_H
#define K210_SD_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int           type;        /* 0=SDv1, 1=SDv2, 2=SDHC */
    unsigned char cid[16];
    char          cid_text[33];
} K210_SD_INFO;

/* Returns 0 on success, negative on failure. */
int k210_sd_init(K210_SD_INFO *info);

#ifdef __cplusplus
}
#endif

#endif /* K210_SD_H */
