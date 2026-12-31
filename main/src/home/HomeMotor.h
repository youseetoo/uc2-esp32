#pragma once
#include <PinConfig.h>
#include "../motor/MotorTypes.h"

struct HomeData
{
	uint32_t homeTimeout = 10000; // ms
	int32_t homeSpeed = 10000;	  // steps/s, without a sign
	int8_t homeDirection = 1;	  // +1 or -1: where the home switch is
	bool homeEndStopPolarity = 0; // normally open
	int32_t homeEndOffset = 0;	  // where the axis goes from home (steps)
	uint32_t homeTimeStarted = 0;
	volatile bool homeIsActive = false; // false ends the task; only a Hold may start the motor
	volatile bool homed = false;		// the last homing since power-up succeeded
	uint homingPhase = 0;  // 0=release-home-endstop, 1=fast approach, 2..7=normal sequence,
	                       // 8..10=post-release safety, 12=offset+done,
	                       // 13=escape WRONG endstop, 14=wait for wrong-endstop release,
	                       // 15..17=final back-off OFF the endstop before zeroing,
	                       // 18..20=hard homing: ram mechanical stop, back off, re-home
	uint16_t homeRetractDistance = 2000; // Steps to retract after hitting endstop
	// Hard homing (18..20): after the first home, drive past it into the mechanical
	// stop so both motors of a dual-motor axis stall there and square up, back off,
	// then run a second normal homing cycle. One-shot, set per startHome().
	bool hardHome = false;
	uint16_t hardHomeOvershoot = 1000; // steps driven from home toward the mechanical stop
	uint16_t hardHomeBackoff = 3000;   // steps backed off the stop before re-homing
};

#pragma pack(push,1)
struct HomeState
{
	bool isHoming = false;
	bool isHomed = false;
	int homeInEndposReleaseMode = 0;
	uint32_t currentPosition = 0;
	int axis = 0;
};
#pragma pack(pop)

// Homes an axis of this board in a task of its own. It is a motor command like the
// others: FocusMotor::command() starts and stops it, and its end is that command's end.
namespace HomeMotor
{
	void setup();
	// False when it cannot start. The caller holds the motors (FocusMotor::Hold).
	bool startHome(int axis, const HomeParams &params);
	// Returns when the task has ended. The caller must not hold the motors.
	void stopHome(int axis);
	bool isHomed(int axis); // False after a restart, although the position is restored
};
