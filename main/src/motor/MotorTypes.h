#pragma once


const int32_t MAX_VELOCITY_A = 20000;
const int32_t MAX_ACCELERATION_A = 600000;
const int32_t DEFAULT_ACCELERATION = 100000;

#pragma pack(push,1)
struct MotorState {
	int32_t currentPosition = 0;
	bool isRunning = 0;
	uint8_t axis = 0;
};
#pragma pack(pop)

#pragma pack(push,1)
struct MotorAction
{
	// Runtime motor commands - sent frequently via CAN/I2C
	int32_t targetPosition = 0;
	int32_t speed = 0;
	bool isforever = false;
	bool absolutePosition = false;
	bool isStop = false;
}__attribute__((packed));
#pragma pack(pop)

// Legacy alias for backwards compatibility
typedef MotorAction MotorDataReduced;


#pragma pack(push,1)
struct MotorSettings
{
	// Motor configuration settings - sent once or rarely
	bool directionPinInverted = false;
	bool joystickDirectionInverted = false;
	bool isaccelerated = false;
	bool isEnable = true;
	int32_t maxspeed = 200000;
	int32_t acceleration = 0;
	
	// Trigger settings
	bool isTriggered = false;
	int32_t offsetTrigger = 0;
	int32_t triggerPeriod = -1;
	int triggerPin = -1;
	
	// Pin configuration (can be removed if handled via PinConfig)
	int dirPin = -1;
	int stpPin = -1;

	// Hard limit settings (emergency stop on endstop hit)
	bool hardLimitEnabled = false;  // Enabled by default
	bool hardLimitPolarity = 0;    // 0 = normally open (NO), 1 = normally closed (NC)
}__attribute__((packed));
#pragma pack(pop)



#pragma pack(push,1)
struct MotorData
{
	// Runtime action fields
	int32_t speed = 0;
	int32_t targetPosition = 0;
	int32_t currentPosition = 0;
	int isforever = false;
	bool absolutePosition = false;
	bool isStop = false;
	
	// Internal state
	bool stopped = true;
	bool endstop_hit = false;
	bool isHoming = false; // homing in progress - ignore soft limits
	
	// Settings - these should eventually be moved to MotorSettings
	bool directionPinInverted = false;
	bool joystickDirectionInverted = false;
	// Per-axis joystick speed-scaling multiplier. Runtime default is loaded
	// from pinConfig.JOYSTICK_SPEED_MULTIPLIER[_Z] in FocusMotor::fill_data(),
	// but can be overridden and persisted via /motor_act "speedmult" (see
	// MotorJsonParser). The 1.0f here is only a compile-time placeholder,
	// always overwritten before use.
	float joystickSpeedMultiplier = 1.0f;
	bool isaccelerated = false;
	bool isEnable = true;
	int32_t maxspeed = 200000;
	int32_t acceleration = 0;
	bool isTriggered = false;
	int32_t offsetTrigger = 0;
	int32_t triggerPeriod = -1;
	int triggerPin = -1;
	int dirPin = -1;
	int stpPin = -1;

	// Hard limit runtime state (settings are in MotorSettings, sent via CAN to slaves)
	bool hardLimitEnabled = false;   // Runtime copy from MotorSettings
	bool hardLimitPolarity = 0;     // Runtime copy from MotorSettings (0=NO, 1=NC)
	bool hardLimitTriggered = false; // One-shot rising-edge flag for telemetry; lockout uses hardLimitLockoutDir

	// Directional lockout after a hard-limit hit.
	//  0 = no lockout active
	// +1 = endstop hit while moving in positive direction => only negative motion allowed
	// -1 = endstop hit while moving in negative direction => only positive motion allowed
	int8_t hardLimitLockoutDir = 0;

	// Last commanded direction (+1, -1, or 0). Updated by startStepper().
	int8_t lastCommandedDir = 0;

}__attribute__((packed));
#pragma pack(pop)



// Homing: drive to the end switch, back off it, and call that place 0
struct HomeParams
{
	int32_t timeout = 0;    // ms
	int32_t speed = 0;      // steps/s
	int8_t direction = -1;  // where the switch is: -1 or +1
	int8_t polarity = -1;   // level of the pressed switch, -1 = as configured
	int32_t offset = 0;     // steps to drive from 0 at the end
	bool hard = false;      // square up a dual-motor axis at the mechanical stop first

	// From 0 back onto the home switch and past it: homing ignores the end switches
	bool offsetIntoSwitch() const { return direction < 0 ? offset < 0 : offset > 0; }
};

// What an axis is told to do, whoever says it: the host, a scan, the gamepad, or
// the master over the CAN bus. FocusMotor::command() runs it.
struct MotorCommand
{
	enum Kind : uint8_t { Move, Jog, Stop, Home };
	Kind kind = Stop;
	uint8_t id = 0;            // in the reports of this axis from now on (MotionReport.h), 0 = nobody asks
	int32_t target = 0;        // Move: where to, in steps
	bool relative = false;     // Move: target is a distance
	int32_t speed = 0;         // steps/s; the sign of a jog is its direction
	int32_t acceleration = 0;  // steps/s^2, 0 = as before
	uint8_t closedLoop = 0xFF; // Move: AxisMode for this move only, 0xFF = the mode of the axis
	HomeParams home;
};


enum Stepper
{
	A =0,
	X,
	Y,
	Z, 
	B, 
	C,
	D,
	E,
	F,
	G
};
