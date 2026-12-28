#include <PinConfig.h>

#include "MessageController.h"
#include "cJsonTool.h"
#include "Arduino.h"
#include "../serial/SerialProcess.h"

namespace MessageController
{
	const char * TAG = "MessageController";
	
	void setup()
	{
		log_d("Setup MessageController");
	}

	// Loop function - currently not used as long-press is handled in main.cpp
	void loop()
	{
		// Long-press handling is done in main.cpp checkBtButtonLongPress()
	}

    void triangle_changed_event(int pressed)
    {
		if (pressed)
			sendMesageSerial(1, 1);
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