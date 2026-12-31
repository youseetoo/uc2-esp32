#include <PinConfig.h>
#include "HomeMotor.h"
#include "Arduino.h"
#include "../digitalin/DigitalInController.h"
#include "../motor/FocusMotor.h"

namespace HomeMotor
{
	static HomeData *hdata[MOTOR_AXIS_COUNT] = {nullptr};
	static TaskHandle_t homingTaskHandles[4] = {nullptr, nullptr, nullptr, nullptr}; // axes 0-3 only

	// Starts the motor for one phase. speed carries the direction, distance (steps, no
	// sign) says how far; 0: until it is stopped. False when the motor does not start,
	// or when a Stop has ended the homing in the meantime.
	static bool run(int axis, int32_t speed, int32_t distance = 0)
	{
		MotorData *md = FocusMotor::getData()[axis];
		for (int attempt = 1; attempt <= 5; attempt++)
		{
			{
				FocusMotor::Hold hold;
				if (!hdata[axis]->homeIsActive)
					return false;
				// The direction in both values: FastAccelStepper takes it from the
				// target, AccelStepper from the speed.
				md->isforever = distance == 0;
				md->targetPosition = speed < 0 ? -distance : distance;
				md->absolutePosition = false;
				md->speed = speed;
				md->maxspeed = abs(speed);
				md->isaccelerated = distance != 0;
				md->acceleration = MAX_ACCELERATION_A;
				md->isEnable = true;
				md->isStop = false;
				FocusMotor::startStepper(axis);
				if (FocusMotor::isRunning(axis))
				{
					log_i("[Homing Task] Axis %d phase %d: speed %d, distance %d",
						  axis, hdata[axis]->homingPhase, speed, distance);
					return true;
				}
			}
			log_w("[Homing Task] Axis %d phase %d: motor not running, attempt %d/5",
				  axis, hdata[axis]->homingPhase, attempt);
			vTaskDelay(pdMS_TO_TICKS(50));
		}
		return false;
	}

	static void stopAndSettle(int axis, uint32_t ms)
	{
		FocusMotor::stopStepper(axis);
		vTaskDelay(pdMS_TO_TICKS(ms));
	}

	// CNC-style homing: fast to the end switch, back, slowly to the switch, off the
	// switch, home = 0. What is started in one phase is waited for in the next.
	static void homingTask(void *parameter)
	{
		const int axis = (int)(intptr_t)parameter;
		log_i("[Homing Task] Started for axis %d", axis);

		HomeData *hd = hdata[axis];
		const int endstopInput = axis == Stepper::A ? 4 : axis; // X 1, Y 2, Z 3
		const int32_t towards = hd->homeDirection * hd->homeSpeed; // to the home switch
		uint32_t phaseStartTime = millis();
		MotionEnd end = MotionEnd::Open;

		while (hd->homeIsActive && end == MotionEnd::Open)
		{
			if (millis() - hd->homeTimeStarted > hd->homeTimeout)
			{
				log_e("[Homing Task] Axis %d timeout in phase %d", axis, hd->homingPhase);
				end = MotionEnd::Timeout;
				break;
			}

			const bool endstopTriggered = DigitalInController::getDigitalVal(endstopInput) == hd->homeEndStopPolarity;
			const bool arrived = millis() - phaseStartTime > 100 && !FocusMotor::isRunning(axis);
			const uint phase = hd->homingPhase;
			bool started = true;

			switch (phase)
			{
			case 0: // On the home switch at the start: off it first
				started = run(axis, -towards);
				hd->homingPhase = 8;
				break;

			case 1: // Fast approach
				started = run(axis, towards);
				hd->homingPhase = 2;
				break;

			case 2:
				if (endstopTriggered)
				{
					stopAndSettle(axis, 100);
					hd->homingPhase = 3;
				}
				break;

			case 3: // Retract
				started = run(axis, -towards, hd->homeRetractDistance);
				hd->homingPhase = 4;
				break;

			case 4:
				if (arrived)
					hd->homingPhase = 5;
				break;

			case 5: // Slow approach
				vTaskDelay(pdMS_TO_TICKS(100));
				// FIXME: if we are driving too fast >18000 then the direction change in the fastaccelstepper is not taken into account :/
				started = run(axis, towards / 4);
				hd->homingPhase = 6;
				break;

			case 6:
				if (endstopTriggered)
				{
					// Zeroing here (on the switch) would leave the axis sitting on
					// a pressed endstop: the next move in the home direction starts
					// already-triggered, generates no fresh endstop edge, and slams
					// the mechanical stop. Phases 15-17 drive off the switch first.
					stopAndSettle(axis, 200);
					hd->homingPhase = 15;
				}
				break;

			case 7: // Home is set
				if (hd->hardHome) // first cycle of a hard homing done -> ram the stop
				{
					hd->homingPhase = 18;
					break;
				}
				if (hd->homeEndOffset != 0)
					started = run(axis, hd->homeEndOffset > 0 ? hd->homeSpeed : -hd->homeSpeed, abs(hd->homeEndOffset));
				hd->homingPhase = 12;
				break;

			case 8: // Released: a safety distance more, then the normal sequence
				if (!endstopTriggered)
				{
					stopAndSettle(axis, 100);
					hd->homingPhase = 9;
				}
				break;

			case 9:
				started = run(axis, -towards, 2000);
				hd->homingPhase = 10;
				break;

			case 10:
				if (arrived)
				{
					vTaskDelay(pdMS_TO_TICKS(100));
					hd->homingPhase = 1;
				}
				break;

			case 12: // At the offset
				if (arrived)
					end = MotionEnd::Reached;
				break;

			case 13: // Escape WRONG endstop (move toward homeDirection)
				// Used when both physical endstops share one GPIO and the axis was last
				// commanded opposite to homeDirection -> we are trapped on the far side.
				// Moving in -homeDirection (Phase 0 behaviour) would push further into the
				// wall, so instead we drive in +homeDirection until the shared signal
				// releases, then resume normal homing at Phase 1.
				started = run(axis, towards);
				hd->homingPhase = 14;
				break;

			case 14:
				if (!endstopTriggered)
				{
					stopAndSettle(axis, 100);
					hd->homingPhase = 1;
				}
				break;

			case 15: // Back off - drive OFF the endstop (escape dir)
				started = run(axis, -towards / 4);
				hd->homingPhase = 16;
				break;

			case 16: // Released -> N more steps off, then zero
				if (!endstopTriggered)
				{
					stopAndSettle(axis, 100);
					if (pinConfig.homeEndstopReleaseSteps > 0)
						started = run(axis, -towards / 4, pinConfig.homeEndstopReleaseSteps);
					hd->homingPhase = 17;
				}
				break;

			case 17:
				if (arrived)
				{
					FocusMotor::setPosition(static_cast<Stepper>(axis), 0);
					hd->homingPhase = 7;
				}
				break;

			case 18: // Hard homing - drive past home into the mechanical stop
				// Endstop and hard limit are ignored while isHoming. The leading
				// motor of a dual-motor axis stalls at the stop until the lagging
				// one catches up, which squares the axis. Slow speed = gentle stall.
				// The timeout restarts here so overshoot + re-home get a full budget.
				hd->homeTimeStarted = millis();
				started = run(axis, towards / 4, hd->hardHomeOvershoot);
				hd->homingPhase = 19;
				break;

			case 19: // Back off the mechanical stop
				if (arrived)
				{
					vTaskDelay(pdMS_TO_TICKS(100)); // settle before the direction change
					started = run(axis, -towards, hd->hardHomeBackoff);
					hd->homingPhase = 20;
				}
				break;

			case 20: // Run a second, normal homing cycle
				if (arrived)
				{
					vTaskDelay(pdMS_TO_TICKS(100));
					hd->hardHome = false; // one-shot: the next pass through Phase 7 finishes normally
					// Back-off should have cleared the switch; if not, release it first.
					hd->homingPhase = endstopTriggered ? 0 : 1;
				}
				break;
			}

			if (!started)
			{
				log_e("[Homing Task] Axis %d phase %d: the motor does not start", axis, phase);
				end = MotionEnd::Error;
			}
			else if (hd->homingPhase != phase)
				phaseStartTime = millis();

			// Small delay to prevent task hogging CPU
			vTaskDelay(pdMS_TO_TICKS(10));
		}

		{
			FocusMotor::Hold hold;
			if (hd->homeIsActive) // else a Stop has done this
			{
				FocusMotor::stopStepper(axis);
				hd->homed = end == MotionEnd::Reached;
				if (hd->homed)
					FocusMotor::clearHardLimitTriggered(axis);
				FocusMotor::close(axis, end);
			}
			hd->homeIsActive = false;
			FocusMotor::getData()[axis]->isHoming = false;
			homingTaskHandles[axis] = nullptr;
		}
		log_i("[Homing Task] Axis %d task ends", axis);
		vTaskDelete(nullptr); // Delete self
	}

	bool startHome(int axis, const HomeParams &params)
	{
		if (axis < 0 || axis >= 4 || homingTaskHandles[axis] != nullptr ||
			params.speed == 0 || params.offsetIntoSwitch())
		{
			log_e("Axis %d cannot be homed like this", axis);
			return false;
		}
		HomeData *hd = hdata[axis];
		MotorData *md = FocusMotor::getData()[axis];
		hd->homeTimeout = params.timeout;
		hd->homeSpeed = abs(params.speed);
		hd->homeDirection = params.direction >= 0 ? 1 : -1;
		hd->homeEndOffset = params.offset;
		hd->hardHome = params.hard;
		hd->homed = false;
		log_i("Start home for axis %i with timeout %i, speed %i, direction %i, endstop polarity %i, offset %i, hard %i",
			  axis, params.timeout, params.speed, params.direction, params.polarity, params.offset, (int)params.hard);

		// The home endstop and the hard-limit endstop are the SAME physical signal, so
		// there is one polarity for both: a homing that brings one sets it (persisted).
		if (params.polarity >= 0 && md->hardLimitPolarity != (params.polarity == 1))
			FocusMotor::setHardLimit(axis, md->hardLimitEnabled, params.polarity == 1);
		hd->homeEndStopPolarity = md->hardLimitPolarity;

		// Check initial endstop state to determine starting mode.
		// hardLimitLockoutDir is the AUTHORITATIVE "we are physically against
		// an endstop" signal: it's set by FocusMotor whenever a hard-limit trip
		// occurs (using the correctly configured hardLimitPolarity) and only
		// cleared when the GPIO physically releases AND the motor is idle.
		// We do NOT fall back to a polarity-dependent GPIO read or to
		// lastCommandedDir here, because both are easily wrong (mismatched
		// polarity inverts the GPIO check; lastCommandedDir reflects the LAST
		// motion regardless of whether it ended in an endstop, so using it as
		// a "trapped" indicator causes Phase 0/13 to alternate on every retry).
		if (md->hardLimitLockoutDir == 0)
			hd->homingPhase = 1; // Not trapped: normal fast approach
		else if (md->hardLimitLockoutDir == hd->homeDirection)
			hd->homingPhase = 0; // Trapped in the HOME endstop: release it first
		else
			hd->homingPhase = 13; // Trapped in the WRONG endstop: escape toward home

		hd->homeTimeStarted = millis();
		hd->homeIsActive = true;
		md->isHoming = true;
		char taskName[32];
		snprintf(taskName, sizeof(taskName), "Homing_Axis_%d", axis);
		if (xTaskCreate(homingTask, taskName, 4096, (void *)(intptr_t)axis, 5, &homingTaskHandles[axis]) != pdPASS)
		{
			log_e("Failed to create homing task for axis %d", axis);
			homingTaskHandles[axis] = nullptr;
			hd->homeIsActive = false;
			md->isHoming = false;
			return false;
		}
		return true;
	}

	void stopHome(int axis)
	{
		if (axis < 0 || axis >= 4 || homingTaskHandles[axis] == nullptr)
			return;
		log_i("Stop homing of axis %d", axis);
		{
			FocusMotor::Hold hold;
			hdata[axis]->homeIsActive = false; // from here on run() starts nothing
			FocusMotor::stopStepper(axis);
		}
		while (homingTaskHandles[axis] != nullptr)
			vTaskDelay(pdMS_TO_TICKS(5));
	}

	bool isHomed(int axis)
	{
		return axis >= 0 && axis < MOTOR_AXIS_COUNT && hdata[axis] && hdata[axis]->homed;
	}

	void setup()
	{
		for (int i = 0; i < MOTOR_AXIS_COUNT; i++)
			hdata[i] = new HomeData();
	}
}
