#pragma once

#include <SDL2/SDL.h>

// Mapeo de botones del DualShock 4 en el port SDL2 de OpenOrbis
// (mismo enum que el sample oficial samples/SDL2 de la toolchain).
enum PadButton {
    PAD_CROSS = 0,
    PAD_CIRCLE = 1,
    PAD_SQUARE = 2,
    PAD_TRIANGLE = 3,
    PAD_L1 = 4,
    PAD_R1 = 5,
    PAD_OPTIONS = 9,
    PAD_L3 = 11,
    PAD_R3 = 12,
    PAD_UP = 13,
    PAD_DOWN = 14,
    PAD_LEFT = 15,
    PAD_RIGHT = 16,
    PAD_TOUCHPAD = 17,
    PAD_L2 = 18,
    PAD_R2 = 19,
    PAD_BUTTON_COUNT = 20
};

struct InputState {
    SDL_Joystick* joy = nullptr;
    SDL_JoystickID instanceId = -1;
    bool connected = false;

    bool rawDown[PAD_BUTTON_COUNT] = {};
    bool down[PAD_BUTTON_COUNT] = {};
    bool pressed[PAD_BUTTON_COUNT] = {};
    Uint8 hat = SDL_HAT_CENTERED;

    float lx = 0.0f, ly = 0.0f; // stick izquierdo, -1..1 con zona muerta
    float rx = 0.0f, ry = 0.0f; // stick derecho

    int lastPressed = -1;
    const char* lastPressedName = "-";
};

void inputInit(InputState& input);
bool inputPump(InputState& input); // false si la app debe cerrarse (SDL_QUIT)
void inputShutdown(InputState& input);
const char* padButtonName(int button);
