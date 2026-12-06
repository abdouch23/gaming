/* Boot card: centered glass card with brand mark, title, progress bar and
 * stage text, drawn straight into the framebuffer backbuffer during init.
 * The static card is painted once; zboot_card_set() repaints only the bar
 * and stage-text strip. */
#ifndef GUI_ZBOOT_CARD_H
#define GUI_ZBOOT_CARD_H

void zboot_card_init(void);
void zboot_card_set(int percent, const char *stage, int is_error);
void zboot_card_end(void);

#endif
