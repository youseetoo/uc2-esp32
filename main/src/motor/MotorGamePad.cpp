#include "MotorGamePad.h"
#include "FocusMotor.h"
#include "Motion.h"
#include "MotorTypes.h"
#include "JoystickAxis.h"
#include <cstring>


// sample pio project e.g. https://github.com/inventonater/flashbike-matrix/blob/master/scratch/tetris/tetris-matrix-s3.cpp

namespace MotorGamePad
{
constexpr float kMaxSpeed       = 5000.0f;   // base max speed

// State variables for fine/coarse mode and button edge detection
static bool isFineMode = false;
static float joystickScaleFactor = 1.0f;
static unsigned long lastOptionsButtonTime = 0; // Track last button press time
static bool optionsButtonWasPressed = false; // Track if button was recently pressed
static const unsigned long BUTTON_DEBOUNCE_TIME = 300; // ms to wait between toggles

// Each axis stays off after a (re)connection until its stick was at rest once
static JoystickAxis::Gate axisGate[4];

// A stop that did not reach a remote axis is sent again, up to this many times
static const uint8_t STOP_RETRIES = 10;
static uint8_t stopRetries[4] = {0, 0, 0, 0};

// Auto-stop on inactivity
static const unsigned long INACTIVITY_TIMEOUT = 10000; // ms of no change before stopping motor
static int lastAxisValues[4] = {0, 0, 0, 0}; // Track last values for each axis
static unsigned long lastAxisChangeTime[4] = {0, 0, 0, 0}; // Track last change time for each axis

	// A step on top of where the axis stands or is on its way to
	static void doSingleStep(int axis, int steps)
	{
		MotorCommand c;
		c.kind = MotorCommand::Move;
		c.target = steps;
		c.relative = true;
		c.speed = 20000;
		c.acceleration = MAX_ACCELERATION_A;
		Motion::drive(axis, c);
	}

	static void stopAxis(int ax)
	{
		// A board that did not take the Stop runs on until somebody stops it, so the
		// axis stays in "running" and gets the next one.
		const bool taken = Motion::drive(ax, MotorCommand());
		if (!taken && stopRetries[ax] < STOP_RETRIES)
		{
			stopRetries[ax]++;
			return;
		}
		stopRetries[ax] = 0;
		axisRunning[ax] = false;
	}

	static void startAxis(int ax, int speed)
	{
		MotorCommand c;
		c.kind = MotorCommand::Jog;
		c.speed = speed;
		c.acceleration = MAX_ACCELERATION_A;
		Motion::drive(ax, c);
		axisRunning[ax] = true;
	}

	inline void handleAxis(int value, int ax)
	{
		if (ax == 0)
		{
			// Cache pindef-based skip decision once to avoid per-call std::string
			// allocations (caused intermittent bad_alloc -> std::terminate when
			// the BT/HID stack already fragmented the heap).
			static const char* cachedPindef = nullptr;
			static bool skipAxisA = false;
			const char* pn = pinConfig.pindefName ? pinConfig.pindefName : "";
			if (pn != cachedPindef)
			{
				cachedPindef = pn;
				skipAxisA =
					strcmp(pn, "UC2_3_CAN_HAT_Master") == 0 ||
					strcmp(pn, "UC2_3_CAN_HAT_Master_v2") == 0 ||
					strcmp(pn, "UC2_4_CAN_HYBRID") == 0 ||
					strcmp(pn, "UC2_3_CAN_HAT_Master_v2_debug") == 0 ||
					strcmp(pn, "UC2_4_CAN_HYBRID_debug") == 0 ||
					strcmp(pn, "UC2_4_CAN_HYBRID_Master") == 0 || 
					strcmp(pn, "UC2_canopen_master") == 0;
			}
			if (skipAxisA)
			{
				// In UC2_4_CAN_HYBRID, Axis A is not native - ignore direct joystick control
				return;
			}
		}
		
		if (Motion::hostHas(ax))
			axisGate[ax].reset();
		if (!axisGate[ax].pass(value))
		{
			// held since the pad connected or the host had the axis: wait until it is let go once
			if (axisRunning[ax])
				stopAxis(ax);
			return;
		}

		// Check for inactivity - if value hasn't changed, check timeout
		unsigned long currentTime = millis();
		if (value == lastAxisValues[ax])
		{
			// Value unchanged - check if timeout exceeded
			if (axisRunning[ax] && (currentTime - lastAxisChangeTime[ax] > INACTIVITY_TIMEOUT))
			{
				stopAxis(ax);
				log_d("Motor %d auto-stopped due to inactivity", ax);
			}
		}
		else
		{
			// Value changed - update tracking
			lastAxisValues[ax] = value;
			lastAxisChangeTime[ax] = currentTime;
		}
		
		// dead-zone ────────────────────────────────────────────────────────────
		if (JoystickAxis::atRest(value))
		{
			if (axisRunning[ax])
			stopAxis(ax);
			return;
		}
		
		// Z⇄A mutual exclusion ────────────────────────────────────────────────
		{
			if (ax == Stepper::Z && axisRunning[Stepper::A])
			stopAxis(Stepper::A);
			if (ax == Stepper::A && axisRunning[Stepper::Z])
			stopAxis(Stepper::Z);
		}
		// speed computation ───────────────────────────────────────────────────
		float speed = JoystickAxis::curve(value) * kMaxSpeed;
		
		// per-axis scaling, set with /motor_act "speedmult"; the default is
		// pinConfig.JOYSTICK_SPEED_MULTIPLIER[_Z].
		speed *= FocusMotor::getData()[ax]->joystickSpeedMultiplier;
		
		// Apply fine/coarse mode scaling from MotorGamePad
		speed *= getJoystickScaleFactor();
		
		// Apply direction inversion if configured
		if (FocusMotor::getData()[ax]->joystickDirectionInverted) {
			speed = -speed;
		}
		startAxis(ax, static_cast<int>(speed));

		log_i("Motor %d: raw=%d  speed=%f  scale=%.1f  mode=%s", 
			  ax, value, speed, getJoystickScaleFactor(),
			  isInFineMode() ? "FINE" : "COARSE");
	}

	void xyza_changed_event(int x, int y, int z, int a)
	{
		//log_i("xyza_changed_event x:%d y:%i z:%i a:%i", x,y,z,a);

		// X-Direction
		handleAxis(x, Stepper::X);

		// Y-direction
		handleAxis(y, Stepper::Y);

		// Z-direction
		//if (!FocusMotor::getData()[Stepper::A]->isforever;)
		handleAxis(z, Stepper::Z);

		// A-direction
		//if (!FocusMotor::getData()[Stepper::Z]->isforever;)
		handleAxis(a, Stepper::A);
	}

	void options_changed_event(int pressed)
	{
		// Convert to boolean for clearer logic
		bool isPressed = (pressed != 0);
		unsigned long currentTime = millis();
		
		log_i("options_changed_event: pressed=%d, isPressed=%s, time=%lu", 
			  pressed, isPressed ? "true" : "false", currentTime);
		
		// Only trigger toggle if button is pressed AND enough time has passed since last toggle
		if (isPressed && (currentTime - lastOptionsButtonTime > BUTTON_DEBOUNCE_TIME))
		{
			// Toggle between fine and coarse mode
			isFineMode = !isFineMode;
			joystickScaleFactor = isFineMode ? 0.1f : 1.0f;
			
			log_i("Joystick mode switched to %s (scale factor: %.1f)", 
				  isFineMode ? "FINE" : "COARSE", joystickScaleFactor);
			
			// Update the time of last toggle
			lastOptionsButtonTime = currentTime;
		}
		else if (isPressed)
		{
			log_d("Button press ignored - too soon after last toggle (debounce)");
		}
	}


	void singlestep_event(int left, int right, bool r1, bool r2, bool l1, bool l2)
	{
		// log_i("singlestep_event left:%d right:%i r1:%i r2:%i l1:%i l2:%i", left,right,r1,r2,l1,l2);
		// for r1/l1 move z-axis by 10 steps
		// for r2/l2 move z-axis by 100 steps
		if (r1) doSingleStep(Stepper::Z,   1);
		if (r2) doSingleStep(Stepper::Z,  10);
		if (l1) doSingleStep(Stepper::Z,  -1);
		if (l2) doSingleStep(Stepper::Z, -10);
	}

		float getJoystickScaleFactor()
	{
		return joystickScaleFactor;
	}

	bool isInFineMode()
	{
		return isFineMode;
	}

	void connected_event()
	{
		for (auto &gate : axisGate)
			gate.reset();
		log_i("Gamepad connected - each axis starts once its stick was released");
	}
}
