
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "input.h"
#include "snes.h"
#include "statehandler.h"

Input* input_init(Snes* snes) {
  Input* input = malloc(sizeof(Input));
  input->snes = snes;
  // TODO: handle (where?)
  input->type = INPUT_JOYPAD;
  input->currentState = 0;
  input->mouseDx = input->mouseDy = 0;
  input->mouseLeft = input->mouseRight = false;
  input->mouseSpeed = 0;
  // TODO: handle I/O line (and latching of PPU)
  return input;
}

void input_free(Input* input) {
  free(input);
}

void input_reset(Input* input) {
  input->latchLine = false;
  input->latchedState = 0;
  input->mouseLatched = 0;
}

void input_handleState(Input* input, StateHandler* sh) {
  // TODO: handle types (switch type on state load?)
  sh_handleBytes(sh, &input->type, NULL);
  sh_handleBools(sh, &input->latchLine, NULL);
  sh_handleWords(sh, &input->currentState, &input->latchedState, NULL);
  sh_handleBools(sh, &input->mouseLeft, &input->mouseRight, NULL);
  sh_handleBytes(sh, &input->mouseSpeed, NULL);
  sh_handleInts(sh, (uint32_t*) &input->mouseDx, (uint32_t*) &input->mouseDy, &input->mouseLatched, NULL);
}

// SNES Mouse report, in shift-out order (bit 31 first):
//   8 zero bits, right, left, speed (2 bits), signature 0001,
//   Y direction (1 = up), Y magnitude (7 bits), X direction (1 = left), X magnitude (7 bits).
// Bits past the 32nd read as 1.
static int mouse_scale(int v, uint8_t speed) {
  // Approximation of the mouse's on-board acceleration (bsnes-style).
  if(speed == 1) v = v * 3 / 2;
  else if(speed == 2) v = v * 2;
  return v;
}

static void mouse_latch(Input* input) {
  int dx = mouse_scale(input->mouseDx, input->mouseSpeed);
  int dy = mouse_scale(input->mouseDy, input->mouseSpeed);
  uint32_t xdir = dx < 0, ydir = dy < 0;
  uint32_t xmag = dx < 0 ? -dx : dx, ymag = dy < 0 ? -dy : dy;
  if(xmag > 127) xmag = 127;
  if(ymag > 127) ymag = 127;
  input->mouseLatched =
    ((uint32_t) input->mouseRight << 23) | ((uint32_t) input->mouseLeft << 22) |
    ((uint32_t) input->mouseSpeed << 20) | (1u << 16) |
    (ydir << 15) | (ymag << 8) | (xdir << 7) | xmag;
  input->mouseDx = input->mouseDy = 0;
}

void input_setType(Input* input, uint8_t type) {
  input->type = type;
}

void input_mouseMove(Input* input, int dx, int dy) {
  input->mouseDx += dx;
  input->mouseDy += dy;
}

void input_mouseButtons(Input* input, bool left, bool right) {
  input->mouseLeft = left;
  input->mouseRight = right;
}

void input_latch(Input* input, bool value) {
  bool rising = value && !input->latchLine;
  input->latchLine = value;
  switch(input->type) {
    case INPUT_JOYPAD:
      if(input->latchLine) input->latchedState = input->currentState;
      break;
    case INPUT_MOUSE:
      if(rising) mouse_latch(input);
      break;
  }
}

uint8_t input_read(Input* input) {
  switch(input->type) {
    case INPUT_JOYPAD: {
      if(input->latchLine) input->latchedState = input->currentState;
      uint8_t ret = input->latchedState & 1;
      input->latchedState >>= 1;
      input->latchedState |= 0x8000;
      return ret;
    }
    case INPUT_MOUSE: {
      // Clocking while latched cycles the sensitivity setting.
      if(input->latchLine) {
        input->mouseSpeed = (input->mouseSpeed + 1) % 3;
        mouse_latch(input);
        return 0;
      }
      uint8_t ret = input->mouseLatched >> 31;
      input->mouseLatched = (input->mouseLatched << 1) | 1;
      return ret;
    }
    default:
      return 0;
  }
}
