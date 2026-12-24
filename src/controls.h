#ifndef TJE_CONTROLS_H
#define TJE_CONTROLS_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "config.h"
#include "input.h"

typedef struct TjeControlsUi TjeControlsUi;

typedef enum {
    TJE_CONTROLS_NONE = 0,
    TJE_CONTROLS_CHANGED,
    TJE_CONTROLS_CLOSED
} TjeControlsResult;

TjeControlsUi *tje_controls_ui_create(TjeConfig *cfg);
void tje_controls_ui_destroy(TjeControlsUi *ui);
void tje_controls_ui_open(TjeControlsUi *ui);
bool tje_controls_ui_is_open(const TjeControlsUi *ui);
TjeControlsResult tje_controls_ui_update(TjeControlsUi *ui, const TjeUiEvents *ev,
                                         float mx, float my, double now, double dt);
void tje_controls_ui_draw(TjeControlsUi *ui, SDL_Renderer *ren, double now);

#endif
