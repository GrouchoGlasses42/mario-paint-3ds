
#ifndef INPUT_H
#define INPUT_H

#include <stdint.h>
#include <stdbool.h>

typedef struct Input Input;

#include "snes.h"
#include "statehandler.h"

enum { INPUT_NONE = 0, INPUT_JOYPAD = 1, INPUT_MOUSE = 2 };

struct Input {
  Snes* snes;
  uint8_t type; // INPUT_*
  // latchline
  bool latchLine;
  // for controller
  uint16_t currentState; // actual state
  uint16_t latchedState;
  // for mouse: motion accumulated since the last latch, buttons, sensitivity
  int32_t mouseDx;
  int32_t mouseDy;
  bool mouseLeft;
  bool mouseRight;
  uint8_t mouseSpeed; // 0 = slow, 1 = normal, 2 = fast
  uint32_t mouseLatched; // 32-bit report, next bit to shift out in bit 31
};

Input* input_init(Snes* snes);
void input_free(Input* input);
void input_reset(Input* input);
void input_handleState(Input* input, StateHandler* sh);
void input_latch(Input* input, bool value);
uint8_t input_read(Input* input);
void input_setType(Input* input, uint8_t type);
void input_mouseMove(Input* input, int dx, int dy);
void input_mouseButtons(Input* input, bool left, bool right);

#endif
