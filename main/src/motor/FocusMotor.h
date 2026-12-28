#include <PinConfig.h>
#pragma once
#include "cJsonTool.h"
#include "Arduino.h"
#include "JsonKeys.h"

#include "../config/ConfigController.h"

#include <Preferences.h>
#ifdef USE_TCA9535
#include "../i2c/tca9535.h"
#endif
#include "MotorTypes.h"
#include "MotionReport.h"

#ifdef MOTOR_CONTROLLER
#if !defined USE_FASTACCEL && !defined USE_ACCELSTEP && !defined DIAL_CONTROLLER && !defined CAN_CONTROLLER_CANOPEN
#error Pls set USE_FASTACCEL or USE_ACCELSTEP
#endif
#endif
#if defined USE_FASTACCEL && defined USE_ACCELSTEP
#error Pls set only USE_FASTACCEL or USE_ACCELSTEP, currently both are active
#endif


namespace FocusMotor
{
	// As long as one lives, no other task starts or stops a motor. Nobody may wait for
	// homing to end meanwhile.
	struct Hold
	{
		Hold();
		~Hold();
		Hold(const Hold &) = delete;
	};

	void setup();
	void loop();

	// The one way to move an axis of this board. It ends whatever the axis did
	// before, homing too. report() says from then on how far this command is.
	void command(int axis, const MotorCommand &c);
	AxisReport report(int axis);
	// For the code that runs a command: it is over. Does nothing when it already was.
	void close(int axis, MotionEnd end);

	// The motor itself, for homing and the closed loop.
	bool startStepper(int axis); // with what is in getData()[axis]; false when an end switch locks this direction
	void stopStepper(int axis);
	void setPosition(Stepper s, int pos);
	bool isRunning(int i);
	void setAutoEnable(bool enable);
	void setEnable(bool enable);
	void updateData(int axis); // pull motor data to the data-array
	MotorData **getData();
	
	// Motor position functions
	long getCurrentMotorPosition(int axis); // Get real-time position from FastAccelStepper
	
	// Hard limit functions (emergency stop on endstop hit during normal operation)
	// Only relevant on CAN slave/satellite motor controllers
	void setHardLimit(int axis, bool enabled, bool polarity);
	void checkHardLimits(); // Called in loop to check endstops and emergency stop if triggered (only on slaves)
	void clearHardLimitTriggered(int axis); // Called after successful homing
	// Set + persist (NVS) the directional hard-limit lockout so a stage trapped
	// against an endstop keeps the correct escape direction across a reboot.
	void setHardLimitLockoutDir(int axis, int8_t dir);

};
