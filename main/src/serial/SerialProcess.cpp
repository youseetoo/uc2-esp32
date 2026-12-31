#include <PinConfig.h>
#include "SerialProcess.h"
#include "Endpoints.h"
#include "Arduino.h"
#ifdef ANALOG_IN_CONTROLLER
#include "../analogin/AnalogInController.h"
#endif
#ifdef ANALOG_OUT_CONTROLLER
#include "../analogout/AnalogOutController.h"
#endif
#ifdef BLUETOOTH
#include "../bt/BtController.h"
#endif
#include "../config/ConfigController.h"
#include "../config/RuntimeConfig.h"
#include "../config/NVSConfig.h"
#ifdef DAC_CONTROLLER
#include "../dac/DacController.h"
#endif
#ifdef DIGITAL_IN_CONTROLLER
#include "../digitalin/DigitalInController.h"
#endif
#ifdef DIGITAL_OUT_CONTROLLER
#include "../digitalout/DigitalOutController.h"
#endif
#ifdef HOME_MOTOR
#include "../home/HomeMotor.h"
#endif
#ifdef I2C_MASTER
#include "../i2c/i2c_master.h"
#endif
#ifdef TMC_CONTROLLER
#include "../tmc/TMCController.h"
#endif
#ifdef CAN_CONTROLLER_CANOPEN
#include "../canopen/CANopenModule.h"
#ifndef CANOPEN_OTA_NO_SENDER
#include "../canopen/OtaBinaryReceive.h"
#endif
#endif
#include "../canopen/DeviceRouter.h"
#include "../canopen/RoutingTable.h"
#include "cJsonTool.h"
#include "Reply.h"
#include <atomic>

#ifdef LASER_CONTROLLER
#include "../laser/LaserController.h"
#endif
#ifdef LED_CONTROLLER
#include "../led/LedController.h"
#include "../signal/SignalController.h"  // needs Adafruit_NeoPixel, only in LED builds
#endif
#include "../buzzer/BuzzerController.h"
#ifdef MESSAGE_CONTROLLER
#include "../message/MessageController.h"
#endif
#ifdef MOTOR_CONTROLLER
#include "../motor/Motion.h"
#endif
#ifdef PID_CONTROLLER
#include "../pid/PidController.h"
#endif
#ifdef SCANNER_CONTROLLER
#include "../scanner/ScannerController.h"
#endif
#ifdef GALVO_CONTROLLER
#include "../scanner/GalvoController.h"
#endif
#include "../state/State.h"
#ifdef HEAT_CONTROLLER
#include "../heat/HeatController.h"
#include "../heat/DS18b20Controller.h"
#endif
#ifdef TMP102_CONTROLLER
#include "../tmp102/Tmp102Controller.h"
#endif
#ifdef DISPLAY_CONTROLLER
#include "../display/DisplayController.h"
#endif
#ifdef LEDPANEL_CONTROLLER
#include "../ledpanel/LedPanel.h"
#if defined(DISPLAY_CONTROLLER)
#error "DISPLAY_CONTROLLER (OLED) and LEDPANEL_CONTROLLER both answer /display_act: build only one"
#endif
#endif
#ifdef FAN_CONTROLLER
#include "../fan/FanController.h"
#endif
#ifdef THERMAL_CONTROLLER
#include "../thermal/ThermalController.h"
#endif

namespace SerialProcess
{
	// Requests wait in one queue for the task that runs them, lines in the other
	// for the task that writes them to the port.
	static QueueHandle_t requests = nullptr; // cJSON *
	static QueueHandle_t lines = nullptr;	 // char *, malloc'ed

	static std::atomic<uint32_t> s_lostEvents{0};
	static std::atomic<uint32_t> s_droppedLines{0};

	uint32_t droppedLines() { return s_droppedLines; }

	// Move every field of one object to the end of another one.
	static void moveFields(cJSON *from, cJSON *to)
	{
		while (cJSON *field = cJSON_DetachItemFromArray(from, 0))
			cJSON_AddItemToArray(to, field); // keeps the name
		cJSON_Delete(from);
	}

	static cJSON *run(const char *task, cJSON *request);

	static void writeTask(void *)
	{
		char *line;
		for (;;)
		{
			if (xQueueReceive(lines, &line, portMAX_DELAY) != pdTRUE)
				continue;
			Serial.write((uint8_t *)line, strlen(line));
			Serial.flush();
			free(line);
		}
	}

	// Takes the JSON over. False: not queued.
	static bool put(cJSON *json, TickType_t wait)
	{
		char *text = json ? cJSON_PrintUnformatted(json) : nullptr;
		cJSON_Delete(json);
		if (text == nullptr || lines == nullptr)
		{
			free(text);
			return false;
		}
		const size_t length = strlen(text);
		char *line = (char *)realloc(text, length + 2);
		if (line == nullptr)
		{
			free(text);
			return false;
		}
		line[length] = '\n';
		line[length + 1] = '\0';
		if (xQueueSend(lines, &line, wait) == pdTRUE)
			return true;
		free(line);
		return false;
	}

	void send(cJSON *line)
	{
		if (!put(line, portMAX_DELAY))
			log_e("A line for the host was lost: out of memory");
	}

	void event(const char *name, cJSON *fields)
	{
		cJSON *line = cJSON_CreateObject();
		cJSON_AddStringToObject(line, "event", name);
		moveFields(fields, line);
		const uint32_t lost = s_lostEvents.exchange(0);
		if (lost > 0)
			cJSON_AddNumberToObject(line, "lost", lost);
		if (!put(line, 0))
			s_lostEvents += lost + 1;
	}

	static void reply(int qid, cJSON *body)
	{
		cJSON *line = cJSON_CreateObject();
		cJSON_AddNumberToObject(line, "qid", qid);
		cJSON_AddNumberToObject(line, "ok", Reply::refused(body) ? 0 : 1);
		cJSON_DeleteItemFromObject(body, "qid");
		moveFields(body, line);
		send(line);
	}

	static const char *taskOf(const cJSON *request)
	{
		return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(request, "task"));
	}

	static void handle(cJSON *request)
	{
		const char *task = taskOf(request);
		log_i("Request %s", task ? task : "without a task");
		const int qid = cJsonTool::getJsonInt(request, "qid");
		reply(qid, task ? run(task, request) : Reply::refuse(Reply::BAD_REQUEST, "a request needs a \"task\""));
#ifdef MOTOR_CONTROLLER
		Motion::replied(qid);
#endif
		cJSON_Delete(request);
	}

	static void requestTask(void *)
	{
		cJSON *request;
		for (;;)
			if (xQueueReceive(requests, &request, portMAX_DELAY) == pdTRUE)
				handle(request);
	}

	void letOthersPass()
	{
		cJSON *next;
		while (xQueuePeek(requests, &next, 0) == pdTRUE)
		{
			const char *task = taskOf(next);
			if (task && (strcmp(task, can_act_endpoint) == 0 || strcmp(task, ota_start_endpoint) == 0))
				return;
			xQueueReceive(requests, &next, 0);
			handle(next);
		}
	}

	void setup()
	{
		requests = xQueueCreate(16, sizeof(cJSON *));
		lines = xQueueCreate(32, sizeof(char *));
		xTaskCreate(requestTask, "requests", pinConfig.BT_CONTROLLER_TASK_STACKSIZE, NULL, pinConfig.DEFAULT_TASK_PRIORITY, NULL);
		// Pinned to the core running setup — the core that called Serial.begin()
		// and therefore owns the USB-Serial/JTAG (HWCDC) TX interrupt. In
		// arduino-esp32 2.0.x, HWCDC::write() flushes the TX FIFO from the
		// calling task while the ISR may be filling it; from the other core that
		// race sends a short packet and loses the rest of it (replies > 64 B came
		// back with a chunk missing). On the same core the ISR cannot be
		// interrupted mid-fill by this task.
		xTaskCreatePinnedToCore(writeTask, "serialout", 3072, NULL, pinConfig.DEFAULT_TASK_PRIORITY + 1, NULL, xPortGetCoreID());
		Serial.setTimeout(100);
	}

	void loop()
	{
#if defined(CAN_CONTROLLER_CANOPEN) && !defined(CANOPEN_OTA_NO_SENDER)
		// CANopen path: /ota_start preamble flips this on. Raw firmware bytes
		// are streamed in 4 KB chunks straight to the slave via SDO — no
		// full-image buffer is held on the master.
		// TODO: We are limited to 1khz due to the loop task delay, or?
		if (OtaBinaryReceive::isActive())
		{
			OtaBinaryReceive::processBytes();
			vTaskDelay(pdMS_TO_TICKS(1));
			return;
		}
#endif

		// One line = one request. What does not parse is dropped and counted: a
		// reply to it could not say which request it answers.
		static char line[8192];
		static size_t length = 0; // counts on past the end of the buffer: the line is too long
		while (Serial.available() > 0)
		{
			const char c = Serial.read();
			if (c != '\n' && c != '\r')
			{
				if (length < sizeof(line) - 1)
					line[length] = c;
				length++;
				continue;
			}
			if (length == 0)
				continue;
			const bool fits = length < sizeof(line);
			line[fits ? length : 0] = '\0';
			length = 0;
			cJSON *request = cJSON_Parse(line);
			if (!cJSON_IsObject(request))
			{
				log_w("Dropped a line that is no JSON object: %s", line);
				cJSON_Delete(request);
				s_droppedLines++;
				continue;
			}
			if (xQueueSend(requests, &request, 0) != pdTRUE)
			{
				reply(cJsonTool::getJsonInt(request, "qid"), Reply::refuse(Reply::BUSY, "too many requests are waiting"));
				cJSON_Delete(request);
			}
		}

		// Let other tasks run
		vTaskDelay(pdMS_TO_TICKS(5)); // Reduced from 10ms for faster processing
	}

	// Some handlers answer with a number, below 0 when they refuse.
	static cJSON *body(int code)
	{
		return code < 0 ? Reply::refuse(Reply::BAD_REQUEST, "the values do not fit") : Reply::ok();
	}
	static cJSON *body(cJSON *json) { return json ? json : Reply::ok(); }

	// Runs one request and returns the body of its reply.
	static cJSON *run(const char *task, cJSON *jsonDocument)
	{
		// Devices that sit on this board or on a node of the CAN bus
		if (cJSON *answer = DeviceRouter::routeCommand(task, jsonDocument))
			return answer;

		if (false) // keeps the else-ifs below happy, whichever comes first
			return nullptr;
#ifdef ANALOG_OUT_CONTROLLER
		else if (runtimeConfig.analogOut && strcmp(task, analogout_act_endpoint) == 0)
			return body(AnalogOutController::act(jsonDocument));
		else if (runtimeConfig.analogOut && strcmp(task, analogout_get_endpoint) == 0)
			return body(AnalogOutController::get(jsonDocument));
#endif
#ifdef BLUETOOTH
		else if (runtimeConfig.bluetooth && strcmp(task, bt_connect_endpoint) == 0)
		{
			// {"task":"/bt_connect", "mac":"1a:2b:3c:01:01:01", "psx":2}
			char *mac = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(jsonDocument, "mac")); // jsonDocument["mac"];
			int ps = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(jsonDocument, "psx"));	 // jsonDocument["psx"];
#ifdef BTHID
			BtController::setMacAndConnect(mac);
#endif
#ifdef PSXCONTROLLER
			BtController::connectPsxController(mac, ps);
#endif
			return Reply::ok();
		}
		else if (runtimeConfig.bluetooth && strcmp(task, bt_scan_endpoint) == 0)
		{
			return body(BtController::scanForDevices(jsonDocument));
		}
		else if (runtimeConfig.bluetooth && strcmp(task, bt_disconnect_endpoint) == 0)
		{
			BtController::disconnect();
			return Reply::ok();
		}
#endif

#ifdef DAC_CONTROLLER
		else if (runtimeConfig.dac && strcmp(task, dac_act_endpoint) == 0)
			return body(DacController::act(jsonDocument));
		// else  if (strcmp(task, dac_get_endpoint) == 0)
		//	return body(DacController::get(jsonDocument));
#endif

#ifdef DIGITAL_IN_CONTROLLER
		else if (runtimeConfig.digitalIn && strcmp(task, digitalin_act_endpoint) == 0)
			return body(DigitalInController::act(jsonDocument));
		else if (runtimeConfig.digitalIn && strcmp(task, digitalin_get_endpoint) == 0)
			return body(DigitalInController::get(jsonDocument));
#endif
#ifdef DIGITAL_OUT_CONTROLLER
		// digitalout_act / digitalout_get are now routed through DeviceRouter
		// (see DeviceRouter::handleDigitalOutAct). DeviceRouter handles BOTH
		// the local-pin path (calls DigitalOutController::act) and the
		// remote-CAN path (SDO write to OD 0x2301 on the requested node).
		// The cases here only run if DeviceRouter returned nullptr — i.e.
		// the routing layer is disabled — so we keep the local fallback.
		else if (runtimeConfig.digitalOut && strcmp(task, digitalout_act_endpoint) == 0)
			return body(DigitalOutController::act(jsonDocument));
		else if (runtimeConfig.digitalOut && strcmp(task, digitalout_get_endpoint) == 0)
			return body(DigitalOutController::get(jsonDocument));
#endif

#ifdef I2C_MASTER
		else if (strcmp(task, i2c_get_endpoint) == 0)
			return body(i2c_master::get(jsonDocument));
		else if (strcmp(task, i2c_act_endpoint) == 0)
			return body(i2c_master::act(jsonDocument));
#endif
#if defined(CAN_CONTROLLER_CANOPEN) // CANopen transport — node ID management //
		else if (strcmp(task, can_get_endpoint) == 0)
			return body(CANopenModule::get(jsonDocument));
		else if (strcmp(task, can_act_endpoint) == 0)
			return body(CANopenModule::act(jsonDocument));
#endif
		// laser_get/_act, led_get/_act, motor_get/_act, home_act,
		// tmc_get/_act, galvo_get/_act are handled by DeviceRouter (PR-7.7).
#ifdef LED_CONTROLLER
		// SignalController is only compiled when LED_CONTROLLER is enabled
		// (it shares the NeoPixel/HUB75 backend with the LED array).
		else if (strcmp(task, signal_act_endpoint) == 0 ||
		         strcmp(task, indicator_act_endpoint) == 0)
			return body(SignalController::act(jsonDocument));
		else if (strcmp(task, signal_get_endpoint) == 0)
			return body(SignalController::get(jsonDocument));
#endif
		else if (strcmp(task, buzzer_act_endpoint) == 0)
			return body(BuzzerController::act(jsonDocument));
#ifdef MESSAGE_CONTROLLER
		else if (runtimeConfig.message && strcmp(task, message_get_endpoint) == 0)
			return body(MessageController::get(jsonDocument));
		else if (runtimeConfig.message && strcmp(task, message_act_endpoint) == 0)
			return body(MessageController::act(jsonDocument));
#endif
#ifdef SCANNER_CONTROLLER //TODO: When will this case actually be reached? probably we will always go through the routing? 	
		else if (runtimeConfig.scanner && strcmp(task, scanner_get_endpoint) == 0)
			return body(ScannerController::get(jsonDocument));
		else if (runtimeConfig.scanner && strcmp(task, scanner_act_endpoint) == 0)
			return body(ScannerController::act(jsonDocument));
#endif
#ifdef PID_CONTROLLER
		else if (runtimeConfig.pid && strcmp(task, PID_get_endpoint) == 0)
			return body(PidController::get(jsonDocument));
		else if (runtimeConfig.pid && strcmp(task, PID_act_endpoint) == 0)
			return body(PidController::act(jsonDocument));
#endif

		else if (strcmp(task, state_act_endpoint) == 0)
			// Handled by DeviceRouter::handleStateAct (PR-7.8). Should never
			// reach here; kept as a safety net so a stray state_act doesn't
			// silently fall through.
			return body(State::act(jsonDocument));
		else if (strcmp(task, state_get_endpoint) == 0)
			return body(State::get(jsonDocument));
		else if (strcmp(task, modules_get_endpoint) == 0)
		{
			return body(State::getModules());
		}
		else if (strcmp(task, route_get_endpoint) == 0)
		{
			return body(UC2::RoutingTable::toJson());
		}
		else if (strcmp(task, route_set_endpoint) == 0)
		{
			// {"task":"/route_set","type":"MOTOR","id":4,"where":"REMOTE","nodeId":14,"subAxis":0,"persist":1}
			// {"task":"/route_set","reset":1}   forget persisted routes, rebuild defaults
			// subAxis = axis/channel on the remote node (OD sub-index - 1), default = id.
			// A MOTOR route also sets the HOME and TMC routes of that axis.
			if (cJsonTool::getJsonInt(jsonDocument, "reset") > 0)
			{
				UC2::RoutingTable::resetToDefaults();
				return body(UC2::RoutingTable::toJson());
			}
			else
			{
				cJSON *typeItem = cJSON_GetObjectItem(jsonDocument, "type");
				const char *typeStr = (typeItem && cJSON_IsString(typeItem)) ? typeItem->valuestring : nullptr;
				int logicalId = cJsonTool::getJsonInt(jsonDocument, "id");
				cJSON *whereItem = cJSON_GetObjectItem(jsonDocument, "where");
				const char *whereStr = (whereItem && cJSON_IsString(whereItem)) ? whereItem->valuestring : nullptr;
				int nodeId = cJsonTool::getJsonInt(jsonDocument, "nodeId");
				int subAxis = cJsonTool::getJsonInt(jsonDocument, "subAxis", logicalId);
				bool persist = cJsonTool::getJsonInt(jsonDocument, "persist") > 0;

				UC2::RouteEntry::Type type = UC2::RouteEntry::MOTOR;
				if (typeStr)
				{
					if (strcasecmp(typeStr, "LASER") == 0)
						type = UC2::RouteEntry::LASER;
					else if (strcasecmp(typeStr, "LED") == 0)
						type = UC2::RouteEntry::LED;
					else if (strcasecmp(typeStr, "GALVO") == 0)
						type = UC2::RouteEntry::GALVO;
					else if (strcasecmp(typeStr, "HOME") == 0)
						type = UC2::RouteEntry::HOME;
					else if (strcasecmp(typeStr, "TMC") == 0)
						type = UC2::RouteEntry::TMC;
				}
				UC2::RouteEntry::Where where = UC2::RouteEntry::LOCAL;
				if (whereStr)
				{
					if (strcasecmp(whereStr, "REMOTE") == 0)
						where = UC2::RouteEntry::REMOTE;
					else if (strcasecmp(whereStr, "OFF") == 0 || strcasecmp(whereStr, "disabled") == 0)
						where = UC2::RouteEntry::OFF;
				}
				if (logicalId < 0 || logicalId > 63 ||
					(where == UC2::RouteEntry::REMOTE && (nodeId < 1 || nodeId > 127 || subAxis < 0 || subAxis > 3)))
				{
					return Reply::refuse(Reply::BAD_REQUEST, "id 0-63, REMOTE needs nodeId 1-127 and subAxis 0-3");
				}
				else
				{
					const UC2::RouteEntry::Type types[3] = {type, UC2::RouteEntry::HOME, UC2::RouteEntry::TMC};
					const int nTypes = (type == UC2::RouteEntry::MOTOR) ? 3 : 1;
					for (int k = 0; k < nTypes; k++)
					{
						UC2::RoutingTable::set(types[k], logicalId, where, (uint8_t)nodeId, (uint8_t)subAxis);
						if (persist)
							UC2::RoutingTable::persist(types[k], logicalId, where, (uint8_t)nodeId, (uint8_t)subAxis);
					}
					return body(UC2::RoutingTable::toJson());
				}
			}
		}
#ifdef HEAT_CONTROLLER
		else if (runtimeConfig.heat && strcmp(task, heat_get_endpoint) == 0)
			return body(HeatController::get(jsonDocument));
		else if (runtimeConfig.heat && strcmp(task, heat_act_endpoint) == 0)
			return body(HeatController::act(jsonDocument));
		else if (runtimeConfig.heat && strcmp(task, ds18b20_get_endpoint) == 0)
			return body(DS18b20Controller::get(jsonDocument));
		else if (runtimeConfig.heat && strcmp(task, ds18b20_act_endpoint) == 0)
			return body(DS18b20Controller::act(jsonDocument));
#endif
#ifdef TMP102_CONTROLLER
		else if (runtimeConfig.fan && strcmp(task, temp_get_endpoint) == 0)
			return body(Tmp102Controller::get(jsonDocument));
		else if (runtimeConfig.fan && strcmp(task, temp_act_endpoint) == 0)
			return body(Tmp102Controller::act(jsonDocument));
#endif
#ifdef FAN_CONTROLLER
		else if (runtimeConfig.fan && strcmp(task, fan_act_endpoint) == 0)
			return body(FanController::act(jsonDocument));
		else if (runtimeConfig.fan && strcmp(task, fan_get_endpoint) == 0)
			return body(FanController::get(jsonDocument));
#endif
#ifdef DISPLAY_CONTROLLER
		else if (strcmp(task, display_act_endpoint) == 0)
			return body(DisplayController::act(jsonDocument));
		else if (strcmp(task, display_get_endpoint) == 0)
			return body(DisplayController::get(jsonDocument));
#endif
#ifdef LEDPANEL_CONTROLLER
		// HUB75 LED panel node: the OLED's commands with more keys (DOCS/LED_PANEL_DISPLAY.md)
		else if (strcmp(task, display_act_endpoint) == 0)
			return body(LedPanel::act(jsonDocument));
		else if (strcmp(task, display_get_endpoint) == 0)
			return body(LedPanel::get(jsonDocument));
#endif
#ifdef THERMAL_CONTROLLER
		// NTC heat-sink monitoring on the illumination board. Only compiled in
		// where TMP102_CONTROLLER is not, so the endpoints cannot collide.
		else if (strcmp(task, temp_get_endpoint) == 0)
			return body(ThermalController::get(jsonDocument));
		else if (strcmp(task, temp_act_endpoint) == 0)
			return body(ThermalController::act(jsonDocument));
#endif
		// ── RuntimeConfig endpoints ─────────────────────────────────
		else if (strcmp(task, config_get_endpoint) == 0)
		{
			// Return current runtime configuration as JSON
			cJSON *cfg = NVSConfig::toJson();
			return body(cfg);
		}
		else if (strcmp(task, config_set_endpoint) == 0)
		{
			// Merge partial JSON into runtimeConfig and persist to NVS
			NVSConfig::fromJson(jsonDocument);
			NVSConfig::saveConfig(); // used from the next start on
			return Reply::ok();
		}
		else if (strcmp(task, config_reset_endpoint) == 0)
		{
			// Clear the saved configuration; the defaults apply from the restart on
			NVSConfig::resetConfig();
			State::restartSoon();
			return Reply::ok();
		}
		return Reply::refuse(Reply::UNKNOWN_TASK, "no \"%s\" on this board", task);
	}
}
