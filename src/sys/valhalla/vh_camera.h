// SPDX-License-Identifier: GPL-3.0-or-later

#ifndef __VH_CAMERA_H__
#define __VH_CAMERA_H__

#include <math.h>

/*
The player's camera settings in Valhalla (Settings > Camera), as the engine's cvars. Valhalla
fixes their units so that a setting feels the same in every game; 0 is "the game's own".
*/

const float VH_CAMERA_M_YAW = 0.022f;		// m_yaw and m_pitch: degrees per count at sensitivity 1

// percent of 0.05 degrees per count
inline float VH_MouseSensitivity( int percent ) {
	return percent * 0.01f * 0.05f / VH_CAMERA_M_YAW;
}

// percent of 180 degrees a second at full stick
inline float VH_StickYawSpeed( int percent ) {
	const float speed = percent * 0.01f * 180.0f;
	return speed < 10.0f ? 10.0f : speed > 1000.0f ? 1000.0f : speed;		// in_aim_yawSpeed's range
}

// g_fov is the width of a 4:3 picture, Valhalla's setting that of a 16:9 one of the same height
inline float VH_GameFov( int degrees ) {
	const float toRadians = 3.14159265f / 360.0f;
	return atanf( tanf( degrees * toRadians ) * 0.75f ) / toRadians;
}

#endif /* !__VH_CAMERA_H__ */
