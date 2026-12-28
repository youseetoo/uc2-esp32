#include <PinConfig.h>

#include "MessageController.h"
#include "cJsonTool.h"
#include "Arduino.h"
#include "JsonKeys.h"
#include <Preferences.h>
#include "../canopen/DeviceRouter.h"
#include "../serial/SerialProcess.h"
#ifdef MOTOR_CONTROLLER
#include "../motor/FocusMotor.h"
#include "../motor/MotorTypes.h"
#endif
#ifdef HOME_MOTOR
#include "../home/HomeMotor.h"
#endif

namespace MessageController
{
	const char * TAG = "MessageController";
	
	// Preferences for reading stored home parameters
	static Preferences homePrefs;

	void setup()
	{
		log_d("Setup MessageController");
	}

	// Helper function to start homing with stored preferences
	void startHomingWithStoredParams(int axis)
	{
		#ifdef HOME_MOTOR
		// Read stored homing parameters from preferences
		homePrefs.begin("home", true); // read-only mode
		int homeTimeout = homePrefs.getInt(("to_" + String(axis)).c_str(), 20000); // default 20s timeout
		int homeSpeed = homePrefs.getInt(("hs_" + String(axis)).c_str(), 5000);    // default speed
		int homeMaxspeed = homePrefs.getInt(("hms_" + String(axis)).c_str(), 5000); // default maxspeed
		int homeDirection = homePrefs.getInt(("hd_" + String(axis)).c_str(), 1);    // default direction
		int homeEndStopPolarity = homePrefs.getInt(("hep_" + String(axis)).c_str(), 0); // default polarity
		homePrefs.end();
		
		log_i("Starting homing for axis %d with stored params: timeout=%d, speed=%d, maxspeed=%d, dir=%d, polarity=%d",
			  axis, homeTimeout, homeSpeed, homeMaxspeed, homeDirection, homeEndStopPolarity);
		
		// Route through DeviceRouter so CANopen REMOTE axes are forwarded to the correct slave node
		cJSON* doc = cJSON_CreateObject();
		cJSON* home = cJSON_CreateObject();
		cJSON_AddNumberToObject(home, "stepperid", axis);
		cJSON_AddNumberToObject(home, "speed", homeSpeed);
		cJSON_AddNumberToObject(home, "direction", homeDirection);
		cJSON_AddNumberToObject(home, "timeout", homeTimeout);
		cJSON_AddNumberToObject(home, "endstopRelease", 0);
		cJSON_AddNumberToObject(home, "endstopPolarity", homeEndStopPolarity);
		cJSON_AddItemToObject(doc, "home", home);
		cJSON* resp = DeviceRouter::handleHomeAct(doc);
		if (resp) cJSON_Delete(resp);
		cJSON_Delete(doc);
		
		// Send feedback message (key=100+axis indicates homing started)
		sendMesageSerial(100 + axis, 1);
		#else
		log_w("HOME_MOTOR not defined, cannot perform homing for axis %d", axis);
		#endif
	}
	
	// Loop function - currently not used as long-press is handled in main.cpp
	void loop()
	{
		// Long-press handling is done in main.cpp checkBtButtonLongPress()
	}

    void triangle_changed_event(int pressed)
    {
		// Triangle button: Short press = Emergency release of hard-limit blocked motors
		// Long press handling is done in main.cpp
		
		if (pressed)
		{
			// Perform emergency release of hard-limit blocked motors
			#ifdef MOTOR_CONTROLLER
			log_i("Triangle pressed - Releasing all hard-limit blocked motors");
			int releasedCount = 0;
			
			// Check all motor axes and release any that are blocked
			for (int axis = 0; axis < MOTOR_AXIS_COUNT; axis++)
			{
				if (FocusMotor::getData()[axis]->hardLimitTriggered)
				{
					log_i("Releasing hard-limit on axis %d via homing reset", axis);
					
					#ifdef HOME_MOTOR
					// Use homing event with timeout=0 to clear hard limit
					HomeMotor::startHome(axis, 1, 0, 0, 1, 0, 0, -99);
					HomeMotor::getHomeData()[axis]->homeIsActive = false;
					FocusMotor::getData()[axis]->isHoming = false;
					#endif
					
					// Clear local state
					FocusMotor::clearHardLimitTriggered(axis);
					FocusMotor::setPosition(static_cast<Stepper>(axis), 0);
					FocusMotor::sendMotorPos(axis, 0);
					releasedCount++;
				}
			}
			
			if (releasedCount > 0)
			{
				sendMesageSerial(99, releasedCount);
				log_i("Released %d blocked motor(s)", releasedCount);
			}
			#endif
			
			// Send message for backwards compatibility
			sendMesageSerial(1, 1);
		}
    }

	void cross_changed_event(int pressed)
    {
		// Cross button: Short press action
		// Long press handling is done in main.cpp
		if (pressed)
		{
			log_i("Cross short press");
			sendMesageSerial(2, 1);
		}
    }

	void circle_changed_event(int pressed)
    {
		// Circle button: Short press action
		// Long press handling is done in main.cpp
		if (pressed)
		{
			log_i("Circle short press");
			sendMesageSerial(3, 1);
		}
    }

	void square_changed_event(int pressed)
    {
		// Square button: Short press action
		// Long press handling is done in main.cpp
		if (pressed)
		{
			log_i("Square short press");
			sendMesageSerial(4, 1);
		}
    }

    // Custom function accessible by the API
	
	int act(cJSON *ob)
	{	// {"message":{"key":"message","value":2}} or 
		// {"task":"/message_act", "message":{"key":"message","value":2}}
		/*
		data lookup:
		{
			key 	|	 meaning 		|	value
			--------------------------------
			1		|	snap image		|	0
			2		|	exposure time	|	0....1000000
			3		|	gain			|	0...100

		*/
	ESP_LOGI(TAG, "act");
	cJSON *message = cJSON_GetObjectItem(ob, "message");
		if (message == NULL)
			return -1;
		sendMesageSerial(cJsonTool::getJsonInt(message, "key"), cJsonTool::getJsonInt(message, "value"));
		return 0;
	}

	// Custom function accessible by the API
	// returns json {"Message":{..}}  as qid
	cJSON *get(cJSON *ob)
	{
		cJSON *j = cJSON_CreateObject();
		cJSON *ld = cJSON_CreateObject();
		cJSON_AddItemToObject(j, "message", ld);
		cJsonTool::setJsonInt(ld, "data", 1);
		return j;
	}

	void sendMesageSerial(int key, int value)
	{
		log_i("key: %i, value: %i", key, value);
		cJSON *message = cJSON_CreateObject();
		cJSON_AddNumberToObject(message, "key", key);
		cJSON_AddNumberToObject(message, "data", value);
		SerialProcess::event("message", message);
	}
}