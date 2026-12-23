#ifndef OBLIVION_JPEG_ENCODER_H
#define OBLIVION_JPEG_ENCODER_H

#include <stddef.h>

int oblivion_encode_jpeg(const unsigned char *rgb, int width, int height,
                         int quality, unsigned char *output, unsigned long capacity);

#endif
