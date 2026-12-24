// SPDX-License-Identifier: GPL-3.0-or-later
//
// The SDL3 names in compat/SDL3 on Valhalla's display and devices (vh_public.h).
//
// Valhalla reports which keys and buttons are held, once an update; VH_SampleInput turns
// the changes into events, which the engine reads at its next frame. Characters come from
// the keys with a US layout: Valhalla gives a ROM keys, not text, unless it opens the
// host's own text screen, which is done for a player who is using a gamepad.

#include "../../framework/precompiled.h"
#pragma hdrstop

#include <deque>

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <valhalla.h>
#include <valhalla_webgpu.h>

#include "vh_public.h"

PFN_vkVoidFunction VH_GetVulkanLoader( void );	// vh_vulkan.cpp

namespace {

std::deque< SDL_Event > events;

int frameWidth = 0, frameHeight = 0;

bool relativeMouse = false;
bool textInput = false;

vh_keys heldKeys;
uint8_t heldButtons = 0;
bool capsLock = false;
int repeatKey = 0;
Uint64 repeatAt = 0;

float mouseX = 0.0f, mouseY = 0.0f;			// frame pixels
float pointerX = -1.0f, pointerY = -1.0f;	// where the real pointer last was
bool mousePresent = false;

vh_pad pad;
bool padAnnounced = false;
bool padInUse = false;			// the last button pressed was the pad's, not a key or the mouse's
vh_motion_t motion;

bool textWanted = false;		// a text box took the focus while the pad was in use
bool textOpen = false;			// Valhalla's keyboard is up for it

const Uint64 REPEAT_DELAY_NS = 500000000ull;
const Uint64 REPEAT_NS = 33000000ull;

char Character( int scancode, bool shift, bool caps ) {
	if ( scancode >= SDL_SCANCODE_A && scancode <= SDL_SCANCODE_Z ) {
		return static_cast< char >( ( shift != caps ? 'A' : 'a' ) + scancode - SDL_SCANCODE_A );
	}
	if ( scancode >= SDL_SCANCODE_1 && scancode <= SDL_SCANCODE_0 ) {
		return ( shift ? "!@#$%^&*()" : "1234567890" )[ scancode - SDL_SCANCODE_1 ];
	}
	if ( scancode >= SDL_SCANCODE_MINUS && scancode <= SDL_SCANCODE_SLASH ) {
		return ( shift ? "_+{}|~:\"~<>?" : "-=[]\\#;'`,./" )[ scancode - SDL_SCANCODE_MINUS ];
	}
	if ( scancode >= 84 && scancode <= 99 && scancode != SDL_SCANCODE_KP_ENTER ) {
		return "/*-+\r1234567890."[ scancode - 84 ];	// the keypad
	}
	return scancode == SDL_SCANCODE_SPACE ? ' ' : '\0';
}

SDL_Keymod Modifiers( void ) {
	SDL_Keymod mod = SDL_KMOD_NONE;
	const auto held = []( int key ) { return vh_key_down( &heldKeys, key ) != 0; };
	if ( held( SDL_SCANCODE_LSHIFT ) || held( SDL_SCANCODE_RSHIFT ) ) {
		mod |= SDL_KMOD_SHIFT;
	}
	if ( held( SDL_SCANCODE_LCTRL ) || held( SDL_SCANCODE_RCTRL ) ) {
		mod |= SDL_KMOD_CTRL;
	}
	if ( held( SDL_SCANCODE_LALT ) || held( SDL_SCANCODE_RALT ) ) {
		mod |= SDL_KMOD_ALT;
	}
	if ( held( SDL_SCANCODE_LGUI ) || held( SDL_SCANCODE_RGUI ) ) {
		mod |= SDL_KMOD_GUI;
	}
	if ( capsLock ) {
		mod |= SDL_KMOD_CAPS;
	}
	return mod;
}

// one-character strings, so an event's text outlives the event
const char* TextOf( char c ) {
	static char strings[ 128 ][ 2 ];
	strings[ c & 127 ][ 0 ] = c;
	return strings[ c & 127 ];
}

void PushKey( int scancode, bool down ) {
	const SDL_Keymod mod = Modifiers();
	SDL_Event event = {};
	event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
	event.key.scancode = static_cast< SDL_Scancode >( scancode );
	event.key.key = SDL_GetKeyFromScancode( event.key.scancode, mod, true );
	event.key.mod = mod;
	event.key.down = down;
	events.push_back( event );
	padInUse = false;
	const char c = Character( scancode, ( mod & SDL_KMOD_SHIFT ) != 0, capsLock );
	if ( down && textInput && c != '\0' && ( mod & ( SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI ) ) == 0 ) {
		SDL_Event text = {};
		text.type = SDL_EVENT_TEXT_INPUT;
		text.text.text = TextOf( c );
		events.push_back( text );
	}
}

void SampleKeys( void ) {
	vh_keys now;
	vh_keys_get( 0, &now );	// all up without a keyboard
	const vh_keys before = heldKeys;
	heldKeys = now;			// so a chord made in one update has its modifiers
	for ( int key = 0; key < 256; key++ ) {
		const bool down = vh_key_down( &now, key ) != 0;
		if ( down == ( vh_key_down( &before, key ) != 0 ) ) {
			continue;
		}
		if ( down && key == SDL_SCANCODE_CAPSLOCK ) {
			capsLock = !capsLock;
		}
		PushKey( key, down );
		if ( down && key < SDL_SCANCODE_LCTRL ) {
			repeatKey = key;
			repeatAt = SDL_GetTicksNS() + REPEAT_DELAY_NS;
		} else if ( !down && key == repeatKey ) {
			repeatKey = 0;
		}
	}
	if ( repeatKey != 0 && textInput && SDL_GetTicksNS() >= repeatAt ) {
		repeatAt = SDL_GetTicksNS() + REPEAT_NS;
		PushKey( repeatKey, true );
	}
}

void SamplePointer( void ) {
	vh_pointer_lock( relativeMouse ? 1 : 0 );
	vh_pointer now;
	mousePresent = vh_pointer_get( 0, &now ) != 0;
	if ( !mousePresent ) {
		memset( &now, 0, sizeof( now ) );
	}
	const vh_safe_area area = vh_safe_area_of( Max( frameWidth, 1 ), Max( frameHeight, 1 ), VH_LOGICAL_WIDTH, VH_LOGICAL_HEIGHT );
	if ( mousePresent && !relativeMouse ) {
		float x = 0.0f, y = 0.0f;
		vh_pointer_to_frame( &now, area, &x, &y );
		if ( x != pointerX || y != pointerY ) {	// else a gamepad may have moved the cursor
			pointerX = mouseX = x;
			pointerY = mouseY = y;
		}
	}
	if ( now.dx != 0 || now.dy != 0 ) {
		SDL_Event event = {};
		event.type = SDL_EVENT_MOUSE_MOTION;
		event.motion.xrel = now.dx;
		event.motion.yrel = now.dy;
		events.push_back( event );
	}
	static const Uint8 buttons[ 5 ][ 2 ] = {
		{ VH_MOUSE_LEFT, SDL_BUTTON_LEFT }, { VH_MOUSE_RIGHT, SDL_BUTTON_RIGHT }, { VH_MOUSE_MIDDLE, SDL_BUTTON_MIDDLE },
		{ VH_MOUSE_BACK, SDL_BUTTON_X1 }, { VH_MOUSE_FORWARD, SDL_BUTTON_X2 }
	};
	for ( int i = 0; i < 5; i++ ) {
		if ( ( ( now.buttons ^ heldButtons ) & buttons[ i ][ 0 ] ) != 0 ) {
			SDL_Event event = {};
			event.button.down = ( now.buttons & buttons[ i ][ 0 ] ) != 0;
			event.type = event.button.down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
			event.button.button = buttons[ i ][ 1 ];
			padInUse = false;
			events.push_back( event );
		}
	}
	heldButtons = now.buttons;
	for ( int step = 0; step < abs( now.wheel ); step++ ) {
		SDL_Event event = {};
		event.type = SDL_EVENT_MOUSE_WHEEL;
		event.wheel.y = now.wheel > 0 ? 1.0f : -1.0f;
		events.push_back( event );
	}
}

// Valhalla always has a pad for player 1, real or not; the engine hears of it once it is used
void SamplePad( void ) {
	vh_input( 0, &pad );
	padInUse |= pad.buttons != 0;
	if ( vh_motion( 0, &motion, sizeof( motion ) ) <= 0 ) {
		memset( &motion, 0, sizeof( motion ) );
	}
	if ( !padAnnounced && ( pad.buttons != 0 || pad.lt > 64 || pad.rt > 64 || abs( pad.lx ) > 12000 || abs( pad.ly ) > 12000 ||
		abs( pad.rx ) > 12000 || abs( pad.ry ) > 12000 ) ) {
		padAnnounced = true;
		SDL_Event event = {};
		event.type = SDL_EVENT_GAMEPAD_ADDED;
		event.gdevice.which = 1;
		events.push_back( event );
	}
}

void PressEnter( void ) {
	for ( int down = 1; down >= 0; down-- ) {
		SDL_Event event = {};
		event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
		event.key.scancode = SDL_SCANCODE_RETURN;
		event.key.key = SDLK_RETURN;
		event.key.down = down != 0;
		events.push_back( event );
	}
}

// Valhalla's own keyboard: what it returns is typed into the box, then Enter
void SampleText( void ) {
	if ( textWanted ) {
		textWanted = false;
		static const char prompt[] = "Enter text";
		struct {
			vh_text_request_t	head;
			char				prompt[ sizeof( prompt ) - 1 ];
		} request = {};
		request.head.size = sizeof( request.head ) + sizeof( request.prompt );
		request.head.flags = VH_TEXT_FINAL_ONLY;
		request.head.max_chars = 128;
		request.head.prompt_len = sizeof( request.prompt );
		memcpy( request.prompt, prompt, sizeof( request.prompt ) );
		textOpen = vh_text_request( 0, &request, request.head.size ) >= 0;
	}
	if ( !textOpen ) {
		return;
	}
	if ( !textInput ) {
		vh_text_cancel( 0 );
		textOpen = false;
		return;
	}
	struct {
		vh_text_event_t	head;
		char			text[ 1024 ];
	} answer = {};
	if ( vh_text_event( 0, &answer, sizeof( answer ) ) < static_cast< int >( sizeof( answer.head ) ) || answer.head.kind < VH_TEXT_DONE ) {
		return;
	}
	textOpen = false;
	if ( answer.head.kind != VH_TEXT_DONE ) {
		return;
	}
	for ( int i = 0; i < answer.head.text_len && i < static_cast< int >( sizeof( answer.text ) ); i++ ) {
		if ( answer.text[ i ] >= ' ' && answer.text[ i ] <= '~' ) {	// as from the keys
			SDL_Event text = {};
			text.type = SDL_EVENT_TEXT_INPUT;
			text.text.text = TextOf( answer.text[ i ] );
			events.push_back( text );
		}
	}
	PressEnter();
}

} // namespace

void VH_SampleInput( void ) {
	SampleKeys();
	SamplePointer();
	SamplePad();
	SampleText();
}

void VH_SetFrameSize( int width, int height ) {
	if ( width <= 0 || height <= 0 || ( width == frameWidth && height == frameHeight ) ) {
		return;
	}
	const bool first = frameWidth == 0;
	frameWidth = width;
	frameHeight = height;
	if ( !first ) {
		SDL_Event event = {};
		event.type = SDL_EVENT_WINDOW_RESIZED;
		event.window.data1 = width;
		event.window.data2 = height;
		events.push_back( event );
	}
}

/*
===============================================================================

	SDL

===============================================================================
*/

const char* SDL_GetError( void ) {
	return "not available in a Valhalla ROM";
}

void SDL_free( void* memory ) {
	free( memory );
}

Uint64 SDL_GetTicksNS( void ) {
	return static_cast< Uint64 >( Sys_GetClockTicks() );
}

bool SDL_OpenURL( const char* ) {
	return false;	// a ROM can't open the player's browser
}

bool SDL_SetHint( const char*, const char* ) {
	return true;
}

bool SDL_InitSubSystem( Uint32 ) {
	return true;
}

void SDL_QuitSubSystem( Uint32 ) {
}

const char* SDL_GetCurrentVideoDriver( void ) {
	return "valhalla";
}

bool SDL_PollEvent( SDL_Event* event ) {
	if ( events.empty() ) {
		return false;
	}
	*event = events.front();
	events.pop_front();
	return true;
}

SDL_WindowFlags SDL_GetWindowFlags( SDL_Window* ) {
	return SDL_WINDOW_INPUT_FOCUS;
}

bool SDL_GetWindowSize( SDL_Window*, int* width, int* height ) {
	*width = frameWidth;
	*height = frameHeight;
	return true;
}

bool SDL_GetWindowSizeInPixels( SDL_Window* window, int* width, int* height ) {
	return SDL_GetWindowSize( window, width, height );
}

bool SDL_SetWindowRelativeMouseMode( SDL_Window*, bool enabled ) {
	relativeMouse = enabled;	// asked of the host in the next update
	return true;
}

bool SDL_GetWindowRelativeMouseMode( SDL_Window* ) {
	return relativeMouse;
}

bool SDL_StartTextInput( SDL_Window* ) {
	textInput = true;
	textWanted = padInUse;
	return true;
}

bool SDL_StopTextInput( SDL_Window* ) {
	textInput = false;
	textWanted = false;
	return true;
}

bool SDL_TextInputActive( SDL_Window* ) {
	return textInput;
}

SDL_Keycode SDL_GetKeyFromScancode( SDL_Scancode scancode, SDL_Keymod mod, bool ) {
	switch ( scancode ) {
		case SDL_SCANCODE_RETURN:
		case SDL_SCANCODE_KP_ENTER:		return SDLK_RETURN;
		case SDL_SCANCODE_ESCAPE:		return 27;
		case SDL_SCANCODE_BACKSPACE:	return '\b';
		case SDL_SCANCODE_TAB:			return '\t';
		default:						return Character( scancode, ( mod & SDL_KMOD_SHIFT ) != 0, false );
	}
}

SDL_Window* SDL_GetMouseFocus( void ) {
	// with only a gamepad the menu cursor still has a place: where the stick moved it
	return mousePresent || padAnnounced ? VH_Window() : NULL;
}

Uint32 SDL_GetMouseState( float* x, float* y ) {
	*x = mouseX;
	*y = mouseY;
	return 0;
}

void SDL_WarpMouseInWindow( SDL_Window*, float x, float y ) {
	mouseX = x;
	mouseY = y;
}

bool SDL_ShowCursor( void ) {
	return true;
}

bool SDL_HideCursor( void ) {
	return true;
}

SDL_JoystickID* SDL_GetGamepads( int* count ) {
	*count = 0;		// announced by an event once it is used
	return NULL;
}

SDL_Gamepad* SDL_OpenGamepad( SDL_JoystickID ) {
	return reinterpret_cast< SDL_Gamepad* >( &pad );
}

void SDL_CloseGamepad( SDL_Gamepad* ) {
}

const char* SDL_GetGamepadName( SDL_Gamepad* ) {
	return "Valhalla gamepad";
}

const char* SDL_GetGamepadNameForID( SDL_JoystickID ) {
	return "Valhalla gamepad";
}

bool SDL_GetGamepadButton( SDL_Gamepad*, SDL_GamepadButton button ) {
	static const uint32_t masks[] = {
		VH_A, VH_B, VH_X, VH_Y, VH_SELECT, 0, VH_START, VH_L3, VH_R3, VH_L1, VH_R1, VH_UP, VH_DOWN, VH_LEFT, VH_RIGHT
	};
	return button < sizeof( masks ) / sizeof( masks[ 0 ] ) && ( pad.buttons & masks[ button ] ) != 0;
}

Sint16 SDL_GetGamepadAxis( SDL_Gamepad*, SDL_GamepadAxis axis ) {
	switch ( axis ) {
		case SDL_GAMEPAD_AXIS_LEFTX:			return pad.lx;
		case SDL_GAMEPAD_AXIS_LEFTY:			return pad.ly;
		case SDL_GAMEPAD_AXIS_RIGHTX:			return pad.rx;
		case SDL_GAMEPAD_AXIS_RIGHTY:			return pad.ry;
		// a pad with digital triggers reports only the button
		case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:		return Max< int >( pad.lt, ( pad.buttons & VH_L2 ) != 0 && pad.lt == 0 ? 255 : 0 ) * 128;
		case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:	return Max< int >( pad.rt, ( pad.buttons & VH_R2 ) != 0 && pad.rt == 0 ? 255 : 0 ) * 128;
	}
	return 0;
}

bool SDL_RumbleGamepad( SDL_Gamepad*, Uint16 low, Uint16 high, Uint32 msec ) {
	if ( vh_phase == VH_PHASE_INIT ) {
		return false;	// not allowed there
	}
	vh_haptic_t effect = {};
	effect.kind = VH_HAPTIC_RUMBLE;
	effect.duration_ms = static_cast< uint16_t >( Min< Uint32 >( msec, 5000 ) );
	effect.low = low;
	effect.high = high;
	return vh_haptic( 0, &effect, sizeof( effect ) ) == 1;
}

bool SDL_GamepadHasSensor( SDL_Gamepad*, SDL_SensorType type ) {
	return type == SDL_SENSOR_GYRO && ( motion.flags & VH_MOTION_GYRO ) != 0;
}

bool SDL_SetGamepadSensorEnabled( SDL_Gamepad*, SDL_SensorType, bool enabled ) {
	return enabled;		// read every update, wanted or not
}

bool SDL_GetGamepadSensorData( SDL_Gamepad* gamepad, SDL_SensorType type, float* data, int count ) {
	if ( !SDL_GamepadHasSensor( gamepad, type ) ) {
		return false;
	}
	for ( int i = 0; i < count && i < 3; i++ ) {
		data[ i ] = DEG2RAD( motion.gyro[ i ] * 0.001f );	// the same axes, in thousandths of a degree
	}
	return true;
}

bool SDL_Vulkan_LoadLibrary( const char* ) {
	return vh_gpu_available() != 0;
}

void SDL_Vulkan_UnloadLibrary( void ) {
}

SDL_FunctionPointer SDL_Vulkan_GetVkGetInstanceProcAddr( void ) {
	return reinterpret_cast< SDL_FunctionPointer >( VH_GetVulkanLoader() );
}

char const* const* SDL_Vulkan_GetInstanceExtensions( Uint32* count ) {
	static const char* const names[] = { VK_KHR_SURFACE_EXTENSION_NAME };
	*count = 1;
	return names;
}

bool SDL_Vulkan_CreateSurface( SDL_Window* window, VkInstance, const VkAllocationCallbacks*, VkSurfaceKHR* surface ) {
	*surface = reinterpret_cast< VkSurfaceKHR >( window );
	return true;
}
