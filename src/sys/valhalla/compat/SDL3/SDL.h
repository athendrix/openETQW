// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef __VALHALLA_SDL_H__
#define __VALHALLA_SDL_H__

/*
Not SDL: the few SDL3 names that the engine's keyboard, mouse, gamepad and Vulkan code
use (sys/sdl/sdl_events.cpp, sys/sdl/sdl_gamepad.cpp, renderer/VulkanBackend.cpp), so those
files build unchanged in a Valhalla ROM. vh_sdl.cpp implements them on Valhalla's devices.
*/

#include <stddef.h>
#include <stdint.h>

typedef uint8_t		Uint8;
typedef int16_t		Sint16;
typedef uint16_t	Uint16;
typedef uint32_t	Uint32;
typedef uint64_t	Uint64;

struct SDL_Window;
struct SDL_Gamepad;
typedef Uint32 SDL_JoystickID;
typedef Uint32 SDL_Keycode;
typedef Uint16 SDL_Keymod;
typedef Uint64 SDL_WindowFlags;

const SDL_WindowFlags SDL_WINDOW_INPUT_FOCUS = 0x200;
const Uint32 SDL_INIT_GAMEPAD = 0x2000;
#define SDL_HINT_JOYSTICK_HIDAPI "SDL_JOYSTICK_HIDAPI"

// USB HID usages, which is also what Valhalla reports
enum SDL_Scancode {
	SDL_SCANCODE_A = 4, SDL_SCANCODE_Z = 29,
	SDL_SCANCODE_1 = 30, SDL_SCANCODE_9 = 38, SDL_SCANCODE_0 = 39,
	SDL_SCANCODE_RETURN = 40, SDL_SCANCODE_ESCAPE = 41, SDL_SCANCODE_BACKSPACE = 42, SDL_SCANCODE_TAB = 43,
	SDL_SCANCODE_SPACE = 44, SDL_SCANCODE_MINUS = 45, SDL_SCANCODE_EQUALS = 46, SDL_SCANCODE_LEFTBRACKET = 47,
	SDL_SCANCODE_RIGHTBRACKET = 48, SDL_SCANCODE_BACKSLASH = 49, SDL_SCANCODE_SEMICOLON = 51,
	SDL_SCANCODE_APOSTROPHE = 52, SDL_SCANCODE_GRAVE = 53, SDL_SCANCODE_COMMA = 54, SDL_SCANCODE_PERIOD = 55,
	SDL_SCANCODE_SLASH = 56, SDL_SCANCODE_CAPSLOCK = 57, SDL_SCANCODE_F1 = 58, SDL_SCANCODE_F12 = 69,
	SDL_SCANCODE_PRINTSCREEN = 70, SDL_SCANCODE_SCROLLLOCK = 71, SDL_SCANCODE_PAUSE = 72, SDL_SCANCODE_INSERT = 73,
	SDL_SCANCODE_HOME = 74, SDL_SCANCODE_PAGEUP = 75, SDL_SCANCODE_DELETE = 76, SDL_SCANCODE_END = 77,
	SDL_SCANCODE_PAGEDOWN = 78, SDL_SCANCODE_RIGHT = 79, SDL_SCANCODE_LEFT = 80, SDL_SCANCODE_DOWN = 81,
	SDL_SCANCODE_UP = 82, SDL_SCANCODE_KP_ENTER = 88, SDL_SCANCODE_RETURN2 = 158,
	SDL_SCANCODE_LCTRL = 224, SDL_SCANCODE_LSHIFT = 225, SDL_SCANCODE_LALT = 226, SDL_SCANCODE_LGUI = 227,
	SDL_SCANCODE_RCTRL = 228, SDL_SCANCODE_RSHIFT = 229, SDL_SCANCODE_RALT = 230, SDL_SCANCODE_RGUI = 231,
	SDL_SCANCODE_COUNT = 512
};

const SDL_Keycode SDLK_RETURN = '\r';
const SDL_Keycode SDLK_GRAVE = '`';
const SDL_Keycode SDLK_TILDE = '~';

const SDL_Keymod SDL_KMOD_NONE = 0;
const SDL_Keymod SDL_KMOD_SHIFT = 0x0003;
const SDL_Keymod SDL_KMOD_CTRL = 0x00c0;
const SDL_Keymod SDL_KMOD_ALT = 0x0300;
const SDL_Keymod SDL_KMOD_GUI = 0x0c00;
const SDL_Keymod SDL_KMOD_CAPS = 0x2000;

enum { SDL_BUTTON_LEFT = 1, SDL_BUTTON_MIDDLE, SDL_BUTTON_RIGHT, SDL_BUTTON_X1, SDL_BUTTON_X2 };

enum SDL_GamepadButton {
	SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH,
	SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_GUIDE, SDL_GAMEPAD_BUTTON_START,
	SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
	SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
	SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
	SDL_GAMEPAD_BUTTON_MISC1,
	SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, SDL_GAMEPAD_BUTTON_LEFT_PADDLE2,
	SDL_GAMEPAD_BUTTON_TOUCHPAD,
	SDL_GAMEPAD_BUTTON_MISC2, SDL_GAMEPAD_BUTTON_MISC3, SDL_GAMEPAD_BUTTON_MISC4, SDL_GAMEPAD_BUTTON_MISC5, SDL_GAMEPAD_BUTTON_MISC6,
	SDL_GAMEPAD_BUTTON_COUNT
};

enum SDL_GamepadAxis {
	SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY,
	SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER
};

enum SDL_SensorType { SDL_SENSOR_GYRO = 2 };

enum {
	SDL_EVENT_QUIT = 0x100, SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED,
	SDL_EVENT_WINDOW_FOCUS_GAINED, SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_WINDOW_CLOSE_REQUESTED,
	SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP, SDL_EVENT_TEXT_EDITING, SDL_EVENT_TEXT_INPUT,
	SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_MOUSE_WHEEL,
	SDL_EVENT_GAMEPAD_ADDED, SDL_EVENT_GAMEPAD_REMOVED
};

struct SDL_Event {
	Uint32 type;
	union {
		struct { int data1, data2; } window;
		struct { SDL_Scancode scancode; SDL_Keycode key; SDL_Keymod mod; bool down; } key;
		struct { const char* text; } text;
		struct { const char* text; } edit;
		struct { float xrel, yrel; } motion;
		struct { Uint8 button; bool down; } button;
		struct { float y; } wheel;
		struct { SDL_JoystickID which; } gdevice;
	};
};

const char*		SDL_GetError( void );
void			SDL_free( void* memory );
Uint64			SDL_GetTicksNS( void );
bool			SDL_OpenURL( const char* url );
bool			SDL_SetHint( const char* name, const char* value );
bool			SDL_InitSubSystem( Uint32 flags );
void			SDL_QuitSubSystem( Uint32 flags );
const char*		SDL_GetCurrentVideoDriver( void );
bool			SDL_PollEvent( SDL_Event* event );

SDL_WindowFlags	SDL_GetWindowFlags( SDL_Window* window );
bool			SDL_GetWindowSize( SDL_Window* window, int* width, int* height );
bool			SDL_GetWindowSizeInPixels( SDL_Window* window, int* width, int* height );
bool			SDL_SetWindowRelativeMouseMode( SDL_Window* window, bool enabled );
bool			SDL_GetWindowRelativeMouseMode( SDL_Window* window );

bool			SDL_StartTextInput( SDL_Window* window );
bool			SDL_StopTextInput( SDL_Window* window );
bool			SDL_TextInputActive( SDL_Window* window );
SDL_Keycode		SDL_GetKeyFromScancode( SDL_Scancode scancode, SDL_Keymod mod, bool keyEvent );

SDL_Window*		SDL_GetMouseFocus( void );
Uint32			SDL_GetMouseState( float* x, float* y );
void			SDL_WarpMouseInWindow( SDL_Window* window, float x, float y );
bool			SDL_ShowCursor( void );
bool			SDL_HideCursor( void );

SDL_JoystickID*	SDL_GetGamepads( int* count );
SDL_Gamepad*	SDL_OpenGamepad( SDL_JoystickID id );
void			SDL_CloseGamepad( SDL_Gamepad* pad );
const char*		SDL_GetGamepadName( SDL_Gamepad* pad );
const char*		SDL_GetGamepadNameForID( SDL_JoystickID id );
bool			SDL_GetGamepadButton( SDL_Gamepad* pad, SDL_GamepadButton button );
Sint16			SDL_GetGamepadAxis( SDL_Gamepad* pad, SDL_GamepadAxis axis );
bool			SDL_RumbleGamepad( SDL_Gamepad* pad, Uint16 low, Uint16 high, Uint32 msec );
bool			SDL_GamepadHasSensor( SDL_Gamepad* pad, SDL_SensorType type );
bool			SDL_SetGamepadSensorEnabled( SDL_Gamepad* pad, SDL_SensorType type, bool enabled );
bool			SDL_GetGamepadSensorData( SDL_Gamepad* pad, SDL_SensorType type, float* data, int count );

#endif /* !__VALHALLA_SDL_H__ */
