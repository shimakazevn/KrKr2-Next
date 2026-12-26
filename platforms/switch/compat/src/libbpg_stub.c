/* BPG stub for Switch: old libbpg uses removed FFmpeg APIs and Maitetsu
 * DAT does not need BPG to boot. Decode fails cleanly. */
#include "libbpg.h"
#include <stdlib.h>
struct BPGDecoderContext { int unused; };
BPGDecoderContext *bpg_decoder_open(void) {
    return (BPGDecoderContext *)calloc(1, sizeof(BPGDecoderContext));
}
void bpg_decoder_keep_extension_data(BPGDecoderContext *s, int enable) {
    (void)s; (void)enable;
}
int bpg_decoder_decode(BPGDecoderContext *s, const uint8_t *buf, int buf_len) {
    (void)s; (void)buf; (void)buf_len; return -1;
}
BPGExtensionData *bpg_decoder_get_extension_data(BPGDecoderContext *s) {
    (void)s; return 0;
}
int bpg_decoder_get_info(BPGDecoderContext *s, BPGImageInfo *p) {
    (void)s; (void)p; return -1;
}
int bpg_decoder_start(BPGDecoderContext *s, BPGDecoderOutputFormat out_fmt) {
    (void)s; (void)out_fmt; return -1;
}
void bpg_decoder_get_frame_duration(BPGDecoderContext *s, int *pnum, int *pden) {
    (void)s; if(pnum) *pnum = 0; if(pden) *pden = 1;
}
int bpg_decoder_get_line(BPGDecoderContext *s, void *buf) {
    (void)s; (void)buf; return -1;
}
void bpg_decoder_close(BPGDecoderContext *s) { free(s); }
uint8_t *bpg_decoder_get_data(BPGDecoderContext *s, int *pline_size, int plane) {
    (void)s; (void)pline_size; (void)plane; return 0;
}
int bpg_decoder_get_info_from_buf(BPGImageInfo *p,
                                  BPGExtensionData **pfirst_md,
                                  const uint8_t *buf, int buf_len) {
    (void)p; (void)pfirst_md; (void)buf; (void)buf_len; return -1;
}
void bpg_decoder_free_extension_data(BPGExtensionData *first_md) {
    (void)first_md;
}
