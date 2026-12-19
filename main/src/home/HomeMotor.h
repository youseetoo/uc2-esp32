#include <PinConfig.h>
#pragma once
#include "../motor/FocusMotor.h"
#include "cJSON.h"

#include "Preferences.h"


#pragma pack(push,1)
struct HomeData
{
	uint8_t homeEndposPin = 0;
	uint32_t homeTimeout = 10000; // ms
	int32_t homeSpeed = 10000;
	uint32_t homeMaxspeed = 20000;
	int8_t homeDirection = 1;
	uint32_t homeTimeStarted = 0;
	bool homeIsActive = false;
	uint8_t homeInEndposReleaseMode = 0;  // Legacy field, kept for compatibility
	bool homeEndStopPolarity = 0; // normally open
	uint16_t qid = -1;
	bool precise = false; // Use encoder-based stall detection for homing
	// Latched outcome of the most recent homing run, so a CANopen slave can push
	// it to the master over TPDO (OD 0x2016): 0=idle/none, 2=done, 3=timeout.
	// Set in sendHomeDone(), cleared at the start of startHome().
	uint8_t homeResultCode = 0;
	
	// New CNC-style homing fields
	uint homingPhase = 0;  // 0=release-home-endstop, 1=fast approach, 2..7=normal sequence,
	                       // 8..10=post-release safety, 11..12=offset+done,
	                       // 13=escape WRONG endstop, 14=wait for wrong-endstop release,
	                       // 15..17=final back-off OFF the endstop before zeroing,
	                       // 18..20=hard homing: ram mechanical stop, back off, re-home
	uint16_t homeRetractDistance = 2000;  // Steps to retract after hitting endstop
	int32_t homeFirstHitPosition = 0;  // Position where endstop was first triggered
	int32_t homeEndOffset = 0;  // Final position offset from home (can be positive or negative)
	// Hard homing (18..20): after the first home, drive past it into the mechanical
	// stop so both motors of a dual-motor axis stall there and square up, back off,
	// then run a second normal homing cycle. One-shot, set per startHome().
	bool hardHome = false;
	uint16_t hardHomeOvershoot = 1000;  // steps driven from home toward the mechanical stop
	uint16_t hardHomeBackoff = 3000;    // steps backed off the stop before re-homing
	TaskHandle_t homingTaskHandle = nullptr;  // FreeRTOS task handle
};
#pragma pack(pop)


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

#pragma pack(push,1)
struct StopHomeCommand
{
	uint8_t axis = 0;       // Axis to stop homing on
	uint8_t reserved = 0xFF; // Padding byte - ensures sizeof(StopHomeCommand) == 2
	                         // to prevent collision with 1-byte restart handler in CAN dispatch.
	                         // Without this, StopHomeCommand(axis=0) triggers esp_restart()!
};
#pragma pack(pop)

void processHomeLoop(void * p);
void homingTaskFunction(void *parameter);

#pragma pack(push,1)
namespace HomeMotor
{

	// define preferences
	static Preferences preferences;

	static bool isDEBUG = true;
	static bool isHoming = false;
	
	// Task handles for each axis homing operation
	static TaskHandle_t homingTaskHandles[4] = {nullptr, nullptr, nullptr, nullptr};

	int act(cJSON * ob);
	cJSON * get(cJSON * ob);
	void setup();
	void loop();
    void checkAndProcessHome(Stepper s, int digitalin_val);
	int parseHomeData(cJSON *doc);
	void runStepper(int s);
	void startHome(int axis, int homeTimeout, int homeSpeed, int homeMaxspeed, int homeDirection, int homeEndStopPolarity, int homeEndOffset, int qid, bool hardHome = false);
	void stopHome(int axis);
	HomeData** getHomeData();
	bool isHomed(int axis); // last homing run since power-up succeeded
	void sendHomeDone(int axis, const char* status = "done");
};
#pragma pack(pop)