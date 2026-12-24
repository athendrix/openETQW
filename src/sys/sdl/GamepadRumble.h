// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef __GAMEPAD_RUMBLE_H__
#define __GAMEPAD_RUMBLE_H__

/*
Which vibration a gamepad plays when several things ask for one. A pad plays one effect at a
time and a new one replaces it, so the shots of a machine gun would cut off an explosion: an
effect only gives way to one at least as strong, or once it is over.

low is the big slow motor and high the small fast one, 0 to 1.
*/
class sdGamepadRumble {
public:
	// true: send low and high (0 to 65535) to the pad now, for msec
	bool Play( long long nowMsec, float low, float high, int msec, float strength, unsigned short& outLow, unsigned short& outHigh ) {
		low = Clamp( low ) * Clamp( strength );
		high = Clamp( high ) * Clamp( strength );
		if ( msec <= 0 || low + high <= 0.0f ) {
			return false;
		}
		if ( nowMsec < end && low + high < playing ) {
			return false;
		}
		playing = low + high;
		end = nowMsec + msec;
		outLow = static_cast< unsigned short >( low * 65535.0f );
		outHigh = static_cast< unsigned short >( high * 65535.0f );
		return true;
	}

private:
	// also turns "not a number" into 0
	static float Clamp( float value ) { return value > 0.0f ? ( value < 1.0f ? value : 1.0f ) : 0.0f; }

	float		playing = 0.0f;
	long long	end = 0;
};

#endif /* !__GAMEPAD_RUMBLE_H__ */
