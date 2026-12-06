#include "graphics/renderer.h"
#include "drivers/framebuffer.h"

extern rect_t fb_clip_rect;

renderer_backend_t *g_current_renderer = &g_software_renderer;

void renderer_set_backend(renderer_backend_t *backend) {
    if (backend) {
        g_current_renderer = backend;
    }
}

/* Software Renderer Implementation */

static bool soft_begin_frame(void) {
    return true; /* Always ready */
}

static void soft_execute_queue(RenderQueue *queue) {
    if (!queue || !queue->head) return;
    
    RenderQueueChunk *curr = queue->head;
    while (curr) {
        for (int i = 0; i < curr->count; i++) {
            RenderCommand *cmd = &curr->commands[i];
            
            /* TODO: Apply cmd->clip and cmd->transform to the graphics context here */
            
            switch (cmd->opcode) {
                case RENDER_OP_FILL_RECT:
                    fb_fill_rect_internal(cmd->rect.x, cmd->rect.y, cmd->rect.w, cmd->rect.h, cmd->rect.color);
                    break;
                case RENDER_OP_DRAW_RECT:
                    fb_draw_rect_internal(cmd->rect.x, cmd->rect.y, cmd->rect.w, cmd->rect.h, cmd->rect.color);
                    break;
                case RENDER_OP_DRAW_LINE:
                    fb_draw_line_internal(cmd->line.x0, cmd->line.y0, cmd->line.x1, cmd->line.y1, cmd->line.color);
                    break;
                case RENDER_OP_DRAW_STRING:
                    fb_draw_string_internal(cmd->text.x, cmd->text.y, cmd->text.text, cmd->text.fg, cmd->text.bg);
                    break;
                case RENDER_OP_DRAW_STRING_TRANS:
                    fb_draw_string_transparent_internal(cmd->text.x, cmd->text.y, cmd->text.text, cmd->text.fg);
                    break;
                case RENDER_OP_DRAW_IMAGE: {
                    const ImageCommand *image = &cmd->image;
                    if (!image->pixels || image->w <= 0 || image->h <= 0) break;

                    /* Match the hardware backend: an image command is clipped
                     * by both its explicit clip and the active dirty rectangle.
                     * The previous software backend ignored DRAW_IMAGE entirely,
                     * making window contents disappear or leave stale pixels. */
                    rect_t clip = fb_clip_rect;
                    if (clip.width <= 0 || clip.height <= 0) {
                        clip.x = 0;
                        clip.y = 0;
                        clip.width = fb_get_width();
                        clip.height = fb_get_height();
                    }
                    if (cmd->clip.width > 0 && cmd->clip.height > 0) {
                        if (clip.width <= 0 || clip.height <= 0) {
                            clip = cmd->clip;
                        } else {
                            int x0 = clip.x > cmd->clip.x ? clip.x : cmd->clip.x;
                            int y0 = clip.y > cmd->clip.y ? clip.y : cmd->clip.y;
                            int x1 = clip.x + clip.width;
                            int y1 = clip.y + clip.height;
                            int cx1 = cmd->clip.x + cmd->clip.width;
                            int cy1 = cmd->clip.y + cmd->clip.height;
                            if (cx1 < x1) x1 = cx1;
                            if (cy1 < y1) y1 = cy1;
                            clip.x = x0;
                            clip.y = y0;
                            clip.width = x1 > x0 ? x1 - x0 : 0;
                            clip.height = y1 > y0 ? y1 - y0 : 0;
                        }
                    }

                    int x0 = image->x;
                    int y0 = image->y;
                    int x1 = image->x + image->w;
                    int y1 = image->y + image->h;
                    if (x0 < 0) x0 = 0;
                    if (y0 < 0) y0 = 0;
                    if (x1 > fb_get_width()) x1 = fb_get_width();
                    if (y1 > fb_get_height()) y1 = fb_get_height();
                    if (clip.width > 0 && clip.height > 0) {
                        if (x0 < clip.x) x0 = clip.x;
                        if (y0 < clip.y) y0 = clip.y;
                        if (x1 > clip.x + clip.width) x1 = clip.x + clip.width;
                        if (y1 > clip.y + clip.height) y1 = clip.y + clip.height;
                    }

                    if (x0 >= x1 || y0 >= y1) break;
                    for (int y = y0; y < y1; ++y) {
                        for (int x = x0; x < x1; ++x) {
                            uint32_t color = image->pixels[(y - image->y) * image->w + (x - image->x)];
                            if ((color >> 24) == 0) continue;
                            fb_blend_pixel_clipped(x, y, color, 255, &clip);
                        }
                    }
                    break;
                }
                default:
                    /* Ignored */
                    break;
            }
        }
        curr = curr->next;
    }
}

static void soft_end_frame(void) {
    /* Nothing to do for software */
}

renderer_backend_t g_software_renderer = {
    .begin_frame = soft_begin_frame,
    .execute_queue = soft_execute_queue,
    .end_frame = soft_end_frame,
    .present = NULL
};
