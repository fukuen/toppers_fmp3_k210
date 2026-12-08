/* Minimal bare-metal stdlib.h for the Helix AAC decoder. */
#ifndef K210_HELIX_STDLIB_H
#define K210_HELIX_STDLIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void *malloc(size_t size);
void free(void *ptr);

#ifdef __cplusplus
}
#endif

#endif
