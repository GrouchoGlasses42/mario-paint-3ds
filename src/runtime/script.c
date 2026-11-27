#include "script.h"
#include "ppu.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Game cursor position (16-bit, screen pixels).
#define CURSOR_X 0x04DC
#define CURSOR_Y 0x04DE
#define MOVE_TIMEOUT 600

enum { CMD_TOUCH, CMD_UITOUCH, CMD_STROKE, CMD_WAIT, CMD_UNTIL, CMD_MOVE, CMD_MOVESPRITE, CMD_PRESS, CMD_RELEASE, CMD_RPRESS, CMD_RRELEASE, CMD_PAD, CMD_HOLD, CMD_SHOT, CMD_LOG };

typedef struct Cmd {
  int op;
  int a, b;
  char text[96];
  int c3, c4, c5;
  int line;
} Cmd;

struct Script {
  Cmd* cmds;
  int count, cap;
  int pc;
  int timer;      // frames spent in the current command
  int settled;    // consecutive frames on target (move)
  int cooldown;   // frames to wait for in-flight motion to reach the cursor
  uint8_t buttons;
  uint16_t pad;
  uint32_t frame;
  bool absolute;     // touch mode: cursor placed directly
  bool uiRaw;        // ax/ay are 3DS bottom-screen coordinates (uitap)
  uint16_t held;     // port-2 buttons held until changed (hold)
  int ax, ay;        // absolute cursor position
};

static void add(Script* s, Cmd c) {
  if(s->count == s->cap) {
    s->cap = s->cap ? s->cap * 2 : 64;
    s->cmds = realloc(s->cmds, sizeof(Cmd) * s->cap);
  }
  s->cmds[s->count++] = c;
}

static uint16_t parsePad(const char* t) {
  static const char* names[12] = { "b", "y", "select", "start", "up", "down", "left", "right", "a", "x", "l", "r" };
  uint16_t v = 0;
  char buf[96];
  snprintf(buf, sizeof(buf), "%s", t);
  for(char* tok = strtok(buf, "+"); tok; tok = strtok(NULL, "+")) {
    for(int i = 0; i < 12; i++) if(!strcmp(tok, names[i])) v |= 1 << i;
  }
  return v;
}

Script* script_load(const char* path) {
  FILE* f = fopen(path, "r");
  if(!f) return NULL;
  Script* s = calloc(1, sizeof(Script));
  char line[256];
  int ln = 0;
  while(fgets(line, sizeof(line), f)) {
    ln++;
    char* hash = strchr(line, '#');
    if(hash) *hash = 0;
    char op[32] = {0}, rest[200] = {0};
    if(sscanf(line, "%31s %199[^\n]", op, rest) < 1) continue;
    for(char* p = rest + strlen(rest); p > rest && isspace((unsigned char) p[-1]); ) *--p = 0;
    Cmd c = { .line = ln };
    int x = 0, y = 0;
    if(!strcmp(op, "wait")) { c.op = CMD_WAIT; c.a = atoi(rest); add(s, c); }
    else if(!strcmp(op, "until")) { c.op = CMD_UNTIL; c.a = atoi(rest); add(s, c); }
    else if(!strcmp(op, "move")) { sscanf(rest, "%d %d", &x, &y); c.op = CMD_MOVE; c.a = x; c.b = y; add(s, c); }
    else if(!strcmp(op, "movesprite")) {
      int idx = 0;
      sscanf(rest, "%d %d %d", &idx, &x, &y);
      c.op = CMD_MOVESPRITE; c.c3 = idx; c.a = x; c.b = y; add(s, c);
    }
    else if(!strcmp(op, "touch")) {
      sscanf(rest, "%d %d", &x, &y);
      c.op = CMD_TOUCH; c.a = x; c.b = y; add(s, c);
    }
    else if(!strcmp(op, "tap")) {
      sscanf(rest, "%d %d", &x, &y);
      c.op = CMD_TOUCH; c.a = x; c.b = y; add(s, c);
      c.op = CMD_WAIT; c.a = 1; add(s, c);
      c.op = CMD_PRESS; add(s, c);
      c.op = CMD_WAIT; c.a = 3; add(s, c);
      c.op = CMD_RELEASE; add(s, c);
      c.op = CMD_WAIT; c.a = 4; add(s, c);
    }
    else if(!strcmp(op, "uitap")) {
      sscanf(rest, "%d %d", &x, &y);
      c.op = CMD_UITOUCH; c.a = x; c.b = y; add(s, c);
      c.op = CMD_PRESS; add(s, c);
      c.op = CMD_WAIT; c.a = 3; add(s, c);
      c.op = CMD_RELEASE; add(s, c);
      c.op = CMD_WAIT; c.a = 4; add(s, c);
    }
    else if(!strcmp(op, "stroke")) {
      int x2 = 0, y2 = 0, n = 30;
      sscanf(rest, "%d %d %d %d %d", &x, &y, &x2, &y2, &n);
      c.op = CMD_TOUCH; c.a = x; c.b = y; add(s, c);
      c.op = CMD_WAIT; c.a = 1; add(s, c);
      c.op = CMD_PRESS; add(s, c);
      c.op = CMD_STROKE; c.a = x; c.b = y; c.c3 = x2; c.c4 = y2; c.c5 = n < 1 ? 1 : n; add(s, c);
      c.op = CMD_RELEASE; add(s, c);
      c.op = CMD_WAIT; c.a = 2; add(s, c);
    }
    else if(!strcmp(op, "press")) { c.op = CMD_PRESS; add(s, c); }
    else if(!strcmp(op, "release")) { c.op = CMD_RELEASE; add(s, c); }
    else if(!strcmp(op, "rpress")) { c.op = CMD_RPRESS; add(s, c); }
    else if(!strcmp(op, "rrelease")) { c.op = CMD_RRELEASE; add(s, c); }
    else if(!strcmp(op, "click") || !strcmp(op, "rclick")) {
      bool r = op[0] == 'r';
      c.op = r ? CMD_RPRESS : CMD_PRESS; add(s, c);
      c.op = CMD_WAIT; c.a = 2; add(s, c);
      c.op = r ? CMD_RRELEASE : CMD_RELEASE; add(s, c);
      c.op = CMD_WAIT; c.a = 4; add(s, c);
    }
    else if(!strcmp(op, "drag")) {
      sscanf(rest, "%d %d", &x, &y);
      c.op = CMD_PRESS; add(s, c);
      c.op = CMD_WAIT; c.a = 2; add(s, c);
      c.op = CMD_MOVE; c.a = x; c.b = y; add(s, c);
      c.op = CMD_RELEASE; add(s, c);
      c.op = CMD_WAIT; c.a = 2; add(s, c);
    }
    else if(!strcmp(op, "pad")) {
      char names[96] = {0};
      int n = 1;
      sscanf(rest, "%95s %d", names, &n);
      c.op = CMD_PAD; c.a = parsePad(names); c.b = n; add(s, c);
    }
    else if(!strcmp(op, "hold")) { c.op = CMD_HOLD; c.a = parsePad(rest); add(s, c); }
    else if(!strcmp(op, "shot")) { c.op = CMD_SHOT; snprintf(c.text, sizeof(c.text), "%s", rest); add(s, c); }
    else if(!strcmp(op, "log")) { c.op = CMD_LOG; snprintf(c.text, sizeof(c.text), "%s", rest); add(s, c); }
    else { fprintf(stderr, "%s:%d: unknown command '%s'\n", path, ln, op); fclose(f); script_free(s); return NULL; }
  }
  fclose(f);
  return s;
}

void script_free(Script* s) {
  if(!s) return;
  free(s->cmds);
  free(s);
}

static int clampStep(int err) {
  if(err == 0) return 0;
  int mag = abs(err);
  // Small steps near the target: the game's mouse speed setting scales motion
  // up to 2x, and the cursor reacts one frame late.
  int step = mag > 48 ? 16 : mag > 12 ? 6 : 1;
  return err > 0 ? step : -step;
}

bool script_step(Script* s, Snes* snes, MovieFrame* out, const char** shotName) {
  memset(out, 0, sizeof(*out));
  *shotName = NULL;
  int cx = snes->ram[CURSOR_X] | (snes->ram[CURSOR_X + 1] << 8);
  int cy = snes->ram[CURSOR_Y] | (snes->ram[CURSOR_Y + 1] << 8);
  // Instant commands run back to back; at most one frame of input per call.
  while(s->pc < s->count) {
    Cmd* c = &s->cmds[s->pc];
    switch(c->op) {
      case CMD_PRESS: s->buttons |= 1; s->pc++; continue;
      case CMD_RELEASE: s->buttons &= ~1; s->pc++; continue;
      case CMD_RPRESS: s->buttons |= 2; s->pc++; continue;
      case CMD_RRELEASE: s->buttons &= ~2; s->pc++; continue;
      case CMD_LOG:
        printf("[script] frame %u cursor (%d,%d): %s\n", s->frame, cx, cy, c->text);
        s->pc++;
        continue;
      case CMD_SHOT:
        *shotName = c->text;
        s->pc++;
        break;  // let the frontend take it this frame
      case CMD_WAIT:
        if(s->timer >= c->a) { s->timer = 0; s->pc++; continue; }
        s->timer++;
        break;
      case CMD_TOUCH:
      case CMD_UITOUCH:
        s->absolute = true;
        s->uiRaw = c->op == CMD_UITOUCH;
        s->ax = c->a;
        s->ay = c->b;
        s->pc++;
        continue;
      case CMD_STROKE:
        if(s->timer > c->c5) { s->timer = 0; s->pc++; continue; }
        s->absolute = true;
        s->uiRaw = false;
        s->ax = c->a + (c->c3 - c->a) * s->timer / c->c5;
        s->ay = c->b + (c->c4 - c->b) * s->timer / c->c5;
        s->timer++;
        break;
      case CMD_UNTIL:
        if((int) s->frame >= c->a) { s->pc++; continue; }
        break;
      case CMD_HOLD:
        s->held = c->a;
        s->pc++;
        continue;
      case CMD_PAD:
        if(s->timer >= c->b) { s->timer = 0; s->pad = 0; s->pc++; continue; }
        s->pad = c->a;
        s->timer++;
        break;
      case CMD_MOVE:
      case CMD_MOVESPRITE: {
        s->absolute = false;
        int tx = c->a, ty = c->b;
        if(c->op == CMD_MOVESPRITE) {
          // Target = PPU OAM entry position + offset (follows moving sprites).
          int i = c->c3 & 127;
          int sx = (snes->ppu->oam[i * 2] & 0xff) | (((snes->ppu->highOam[i >> 2] >> ((i & 3) * 2)) & 1) << 8);
          if(sx >= 256) sx -= 512;
          tx += sx;
          ty += snes->ppu->oam[i * 2] >> 8;
        }
        int ex = tx - cx, ey = ty - cy;
        if(++s->timer > MOVE_TIMEOUT) {
          printf("[script] line %d: move %d %d timed out at (%d,%d)\n", c->line, tx, ty, cx, cy);
          s->settled = s->timer = s->cooldown = 0;
          s->pc++;
          continue;
        }
        // Mouse motion reaches the cursor two frames later (latched in the next
        // NMI), so after a correction wait for it before measuring again.
        if(s->cooldown > 0) { s->cooldown--; break; }
        if(ex == 0 && ey == 0) {
          if(++s->settled >= 2) { s->settled = s->timer = 0; s->pc++; continue; }
          break;
        }
        s->settled = 0;
        out->dx = clampStep(ex);
        out->dy = clampStep(ey);
        s->cooldown = 2;
        break;
      }
    }
    break;
  }
  out->buttons = s->buttons;
  out->pad = s->pad | s->held;
  if(s->absolute) {
    out->dx = s->ax;
    out->dy = s->ay;
    out->buttons |= MOVIE_ABSOLUTE;
    if(s->uiRaw) out->buttons |= MOVIE_UIRAW;
  }
  s->frame++;
  return s->pc < s->count || *shotName != NULL;
}
