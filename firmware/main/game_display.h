#pragma once

#include <stdbool.h>
#include <stdint.h>

// Receives a compact game snapshot from the mobile app. True means the panel needs a redraw.
// "clear" (or an empty snapshot) gives the screen back to his eyes.
bool game_display_set(const char* state);
// Refreshes the timeout only while a game is already active; never changes the displayed state.
void game_display_keepalive(void);
bool game_display_active(void);
bool game_display_is_dice(void);
// Clears the game after one minute without a snapshot; the caller redraws the pet.
bool game_display_expire(void);
// True once after a new snapshot, so the panel can paint the whole game and then hold it.
bool game_display_take_frame(void);
// Draws the game in front of the pet; untouched pixels continue to show his eyes.
void game_display_draw(uint16_t* pixels, int x, int y, int w, int h);
