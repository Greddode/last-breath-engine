#ifndef ENGINE_INPUT_H
#define ENGINE_INPUT_H
#include <stdbool.h>

#define INPUT_MAX_ACTIONS 32

void Input_Bind(int action, int key);      // up to 2 keys per action
bool Input_Down(int action);               // held this frame
bool Input_Pressed(int action);            // went down this frame
void Input_MouseDelta(float *dx, float *dy);

// Use for mouse buttons: Input_Bind(ACT_FIRE, INPUT_MOUSE(MOUSE_BUTTON_LEFT));
#define INPUT_MOUSE(b) (1000 + (b))

#endif