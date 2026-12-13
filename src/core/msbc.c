#include "msbc.h"

#include <stdlib.h>

#include "sbc.h"

struct msbc {
    sbc_t sbc;
    struct sbc_frame last;  // concealment reads the frame description: it must be the previous frame's
    int haveFrame;
};

msbc* msbc_new(void) {
    msbc* m = calloc(1, sizeof *m);
    if (m) msbc_reset(m);
    return m;
}

void msbc_free(msbc* m) { free(m); }

void msbc_reset(msbc* m) {
    sbc_reset(&m->sbc);
    m->haveFrame = 0;
}

int msbc_decode(msbc* m, const uint8_t* data, int16_t* pcm) {
    if (!data && !m->haveFrame) return -1;  // nothing to conceal from yet
    struct sbc_frame f = m->last;
    if (sbc_decode(&m->sbc, data, data ? MSBC_FRAME_SIZE : 0, &f, pcm, 1, NULL, 0) != 0) return -1;
    if (data) {
        if (f.mode != SBC_MODE_MONO) {  // not the watch's voice: never let it write a second channel
            m->haveFrame = 0;
            return -1;
        }
        m->last = f;
        m->haveFrame = 1;
    }
    return m->last.nblocks * m->last.nsubbands;
}

int msbc_encode(msbc* m, const int16_t* pcm, uint8_t* out) {
    struct sbc_frame f = {0};
    f.msbc = true;
    f.freq = SBC_FREQ_16K;
    f.mode = SBC_MODE_MONO;
    f.bam = SBC_BAM_LOUDNESS;
    f.nblocks = 15;
    f.nsubbands = 8;
    f.bitpool = 26;
    return sbc_encode(&m->sbc, pcm, 1, NULL, 0, &f, out, MSBC_FRAME_SIZE);
}
