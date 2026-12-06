/*
 * SPDX-License-Identifier: MIT
 *
 * Pixman Image Implementation
 */

#include "pixman.h"
#include "pixman_shim.h"

pixman_image_t *pixman_image_create_bits(pixman_format_code_t format,
                                         int width,
                                         int height,
                                         uint32_t *bits,
                                         int rowstride_bytes) {
    if (width <= 0 || height <= 0) return NULL;

    pixman_image_t *img = (pixman_image_t *)pixman_calloc(1, sizeof(pixman_image_t));
    if (!img) return NULL;

    img->type = 0; // Bits image
    img->format = format;
    img->width = width;
    img->height = height;
    img->stride = rowstride_bytes / 4;
    img->bits = bits;
    img->ref_count = 1;
    img->has_clip = false;

    return img;
}

pixman_image_t *pixman_image_create_solid_fill(const pixman_color_t *color) {
    if (!color) return NULL;

    pixman_image_t *img = (pixman_image_t *)pixman_calloc(1, sizeof(pixman_image_t));
    if (!img) return NULL;

    img->type = 1; // Solid fill
    img->format = PIXMAN_a8r8g8b8;
    img->width = 1;
    img->height = 1;
    img->stride = 1;
    
    // Convert 16-bit color channels to 8-bit ARGB
    uint8_t a = (color->alpha >> 8) & 0xFF;
    uint8_t r = (color->red >> 8) & 0xFF;
    uint8_t g = (color->green >> 8) & 0xFF;
    uint8_t b = (color->blue >> 8) & 0xFF;
    img->solid_color = ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    img->ref_count = 1;
    img->has_clip = false;

    return img;
}

pixman_image_t *pixman_image_create_solid_argb(uint32_t argb) {
    pixman_image_t *img = (pixman_image_t *)pixman_calloc(1, sizeof(pixman_image_t));
    if (!img) return NULL;

    img->type = 1;
    img->format = PIXMAN_a8r8g8b8;
    img->width = 1;
    img->height = 1;
    img->stride = 1;
    img->solid_color = argb;
    img->ref_count = 1;
    img->has_clip = false;

    return img;
}

pixman_image_t *pixman_image_ref(pixman_image_t *image) {
    if (image) {
        image->ref_count++;
    }
    return image;
}

bool pixman_image_unref(pixman_image_t *image) {
    if (!image) return false;

    if (--image->ref_count <= 0) {
        pixman_free(image);
        return true;
    }
    return false;
}

void pixman_image_set_clip_rect(pixman_image_t *image, int x, int y, int width, int height) {
    if (!image) return;
    image->clip.x1 = x;
    image->clip.y1 = y;
    image->clip.x2 = x + width;
    image->clip.y2 = y + height;
    image->has_clip = true;
}

void pixman_image_clear_clip(pixman_image_t *image) {
    if (!image) return;
    image->has_clip = false;
}
