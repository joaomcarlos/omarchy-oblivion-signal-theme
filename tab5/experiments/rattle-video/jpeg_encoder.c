#include "jpeg_encoder.h"

#include <stdio.h>
#include <jpeglib.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

struct oblivion_jpeg_error {
    struct jpeg_error_mgr manager;
    jmp_buf escape;
};

static void oblivion_jpeg_exit(j_common_ptr codec) {
    struct oblivion_jpeg_error *error = (struct oblivion_jpeg_error *)codec->err;
    longjmp(error->escape, 1);
}

int oblivion_encode_jpeg(const unsigned char *rgb, int width, int height,
                         int quality, unsigned char *output, unsigned long capacity) {
    struct jpeg_compress_struct codec;
    struct oblivion_jpeg_error error;
    unsigned char *encoded = NULL;
    unsigned long encoded_size = 0;

    codec.err = jpeg_std_error(&error.manager);
    error.manager.error_exit = oblivion_jpeg_exit;
    if (setjmp(error.escape)) {
        jpeg_destroy_compress(&codec);
        free(encoded);
        return 0;
    }

    jpeg_create_compress(&codec);
    jpeg_mem_dest(&codec, &encoded, &encoded_size);
    codec.image_width = width;
    codec.image_height = height;
    codec.input_components = 3;
    codec.in_color_space = JCS_RGB;
    jpeg_set_defaults(&codec);
    jpeg_set_quality(&codec, quality, TRUE);
    codec.optimize_coding = TRUE;
    jpeg_start_compress(&codec, TRUE);
    while (codec.next_scanline < codec.image_height) {
        JSAMPROW row = (JSAMPROW)(rgb + codec.next_scanline * width * 3);
        jpeg_write_scanlines(&codec, &row, 1);
    }
    jpeg_finish_compress(&codec);
    jpeg_destroy_compress(&codec);

    if (encoded_size <= capacity)
        memcpy(output, encoded, encoded_size);
    free(encoded);
    return encoded_size <= capacity ? (int)encoded_size : 0;
}
