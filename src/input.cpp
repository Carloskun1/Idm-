#include "input.h"

#include <cmath>
#include <cstdio>

#include "log.h"

static const char* kButtonNames[PAD_BUTTON_COUNT] = {
    "CROSS (X)", "CIRCLE (O)", "SQUARE", "TRIANGLE",
    "L1", "R1", "BOTON 6", "BOTON 7",
    "BOTON 8", "OPTIONS", "BOTON 10", "L3",
    "R3", "ARRIBA", "ABAJO", "IZQUIERDA",
    "DERECHA", "TOUCH PAD", "L2", "R2"
};

const char* padButtonName(int button)
{
    if (button < 0 || button >= PAD_BUTTON_COUNT)
        return "-";
    return kButtonNames[button];
}

static float applyDeadZone(SDL_Joystick* joy, int axis)
{
    if (joy == nullptr)
        return 0.0f;
    float v = static_cast<float>(SDL_JoystickGetAxis(joy, axis)) / 32767.0f;
    if (std::fabs(v) < 0.25f)
        return 0.0f;
    if (v > 1.0f)
        v = 1.0f;
    if (v < -1.0f)
        v = -1.0f;
    return v;
}

static void refreshAxes(InputState& input)
{
    input.lx = applyDeadZone(input.joy, 0);
    input.ly = applyDeadZone(input.joy, 1);
    input.rx = applyDeadZone(input.joy, 2);
    input.ry = applyDeadZone(input.joy, 3);
}

static void openJoystick(InputState& input, int deviceIndex)
{
    if (input.joy != nullptr)
        return;
    if (deviceIndex < 0 || deviceIndex >= SDL_NumJoysticks())
        return;
    input.joy = SDL_JoystickOpen(deviceIndex);
    if (input.joy == nullptr) {
        dcmLog("SDL_JoystickOpen(%d) fallo: %s", deviceIndex, SDL_GetError());
        return;
    }
    input.instanceId = SDL_JoystickInstanceID(input.joy);
    input.connected = true;
    dcmLog("DualShock 4 conectado: %s (instancia %d)", SDL_JoystickName(input.joy), static_cast<int>(input.instanceId));
    refreshAxes(input);
}

static void closeJoystick(InputState& input)
{
    if (input.joy != nullptr) {
        SDL_JoystickClose(input.joy);
        input.joy = nullptr;
    }
    input.instanceId = -1;
    input.connected = false;
    input.hat = SDL_HAT_CENTERED;
    for (int i = 0; i < PAD_BUTTON_COUNT; i++)
        input.rawDown[i] = false;
    input.lx = input.ly = input.rx = input.ry = 0.0f;
    dcmLog("DualShock 4 desconectado");
}

void inputInit(InputState& input)
{
    if (SDL_NumJoysticks() > 0)
        openJoystick(input, 0);
    else
        dcmLog("Sin mandos detectados al arrancar");
}

bool inputPump(InputState& input)
{
    for (int i = 0; i < PAD_BUTTON_COUNT; i++)
        input.pressed[i] = false;

    bool running = true;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
        case SDL_QUIT:
            running = false;
            break;
        case SDL_JOYDEVICEADDED:
            openJoystick(input, ev.jdevice.which);
            break;
        case SDL_JOYDEVICEREMOVED:
            if (input.joy != nullptr && ev.jdevice.which == input.instanceId)
                closeJoystick(input);
            break;
        case SDL_JOYBUTTONDOWN:
        case SDL_JOYBUTTONUP: {
            int b = ev.jbutton.button;
            if (b >= 0 && b < PAD_BUTTON_COUNT)
                input.rawDown[b] = (ev.type == SDL_JOYBUTTONDOWN);
            break;
        }
        case SDL_JOYHATMOTION:
            input.hat = ev.jhat.value;
            break;
        case SDL_JOYAXISMOTION:
            refreshAxes(input);
            break;
        default:
            break;
        }
    }

    // Estado combinado: botones + cruzeta (por si el port la entrega como hat).
    bool newDown[PAD_BUTTON_COUNT];
    for (int i = 0; i < PAD_BUTTON_COUNT; i++)
        newDown[i] = input.rawDown[i];
    if (input.hat & SDL_HAT_UP)
        newDown[PAD_UP] = true;
    if (input.hat & SDL_HAT_DOWN)
        newDown[PAD_DOWN] = true;
    if (input.hat & SDL_HAT_LEFT)
        newDown[PAD_LEFT] = true;
    if (input.hat & SDL_HAT_RIGHT)
        newDown[PAD_RIGHT] = true;

    for (int i = 0; i < PAD_BUTTON_COUNT; i++) {
        if (newDown[i] && !input.down[i]) {
            input.pressed[i] = true;
            input.lastPressed = i;
            input.lastPressedName = kButtonNames[i];
        }
        input.down[i] = newDown[i];
    }
    return running;
}

void inputShutdown(InputState& input)
{
    if (input.joy != nullptr)
        SDL_JoystickClose(input.joy);
    input.joy = nullptr;
    input.connected = false;
}
