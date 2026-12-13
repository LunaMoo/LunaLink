// A small C wrapper around Google's libsbc for mSBC (16 kHz mono, 57-byte frames, 120 samples),
// so C++ code never includes sbc.h (its alignas use is C-only).
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MSBC_FRAME_SIZE 57
#define MSBC_SAMPLES 120

typedef struct msbc msbc;
msbc* msbc_new(void);
void msbc_free(msbc* m);
void msbc_reset(msbc* m);
// data == NULL conceals a lost frame. Returns the number of samples written to pcm (120), or -1.
int msbc_decode(msbc* m, const uint8_t* data, int16_t* pcm);
// Encodes 120 samples into one 57-byte frame (for tests). Returns 0 on success.
int msbc_encode(msbc* m, const int16_t* pcm, uint8_t* out);

#ifdef __cplusplus
}
#endif
