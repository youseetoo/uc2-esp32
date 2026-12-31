#include <PinConfig.h>
#include "State.h"
#include "uc2_fw_version.h"
#include "../canopen/OtaImage.h"
#include "../serial/Protocol.h"
#include "../serial/Reply.h"
#include "../serial/SerialProcess.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "../config/ConfigController.h"
#include "../config/NVSConfig.h"
#include "../config/RuntimeConfig.h"
#include "Preferences.h"
#include "cJsonTool.h"
#include "Arduino.h"
#include "JsonKeys.h"
#include <WiFi.h>
#include <WiFiAP.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include "../i2c/i2c_master.h"
#ifdef DIGITAL_IN_CONTROLLER
#include "../digitalin/DigitalInController.h"
#endif

// What this image is, at a fixed place in the .bin file: ESP-IDF links this section right behind its
// app description. The master and ImSwitch read it there before they flash an image (OtaImage.h).
extern const OtaImage::Tag UC2_IMAGE_TAG;
__attribute__((section(".rodata_custom_desc"))) const OtaImage::Tag UC2_IMAGE_TAG = {UC2_FW_IMAGE, UC2_PROTOCOL};

namespace State
{

	// Tracks the logical CAN-bus power state (true = ON). Mirrors the
	// BUSPOWER_OFF_PIN gate so /state_get can report it without reading the pin.
	static bool busPowerOn = true;

	void setBusPower(bool on)
	{
		busPowerOn = on;
		if (pinConfig.BUSPOWER_OFF_PIN >= 0)
		{
			pinMode(pinConfig.BUSPOWER_OFF_PIN, OUTPUT);
			// Active-low-for-on gate: LOW enables bus power, HIGH cuts it.
			digitalWrite(pinConfig.BUSPOWER_OFF_PIN, on ? LOW : HIGH);
		}
		log_i("CAN-bus power %s", on ? "ON" : "OFF");
	}

	bool getBusPower()
	{
		return busPowerOn;
	}

	void setup()
	{
		log_d("Setup State");

		// CAN-bus power defaults to ON at boot (drives BUSPOWER_OFF_PIN LOW).
		// (The buzzer pin is owned by BuzzerController, which sets it up later.)
		if (pinConfig.BUSPOWER_OFF_PIN >= 0)
			setBusPower(true);
	}

	void restartSoon()
	{
		static esp_timer_handle_t timer = nullptr;
		esp_timer_create_args_t args = {};
		args.callback = [](void *) { esp_restart(); };
		args.name = "restart";
		if (timer == nullptr && esp_timer_create(&args, &timer) == ESP_OK)
			esp_timer_start_once(timer, 300000);
	}

	// {"task":"/state_act", "restart":1}
	// {"task":"/state_act", "restart":1, "busrestart":1}  // CAN boards too
	// {"task":"/state_act", "resetPrefs":1}
	// {"task": "/state_act", "buzzer": 1}
	// {"task": "/state_act", "power": 1}  // CAN-bus power: 1=ON (default), 0=OFF
	// {"task": "/state_act", "ota": 1}  // start OTA update mode
	cJSON *act(cJSON *doc)
	{

		// add buzzer control here:
		cJSON *buzzer = cJSON_GetObjectItemCaseSensitive(doc, "buzzer");
		if (buzzer != NULL)
		{
			int buzzerVal = buzzer->valueint;
			if (pinConfig.BUZZER_PIN >= 0)
			{
				if (buzzerVal > 0)
				{
					digitalWrite(pinConfig.BUZZER_PIN, HIGH);
				}
				else
				{
					digitalWrite(pinConfig.BUZZER_PIN, LOW);
				}
			}
		}
		// CAN-bus power control: {"task":"/state_act","power":0|1}
		cJSON *power = cJSON_GetObjectItemCaseSensitive(doc, "power");
		if (power != NULL)
		{
			setBusPower(power->valueint > 0);
		}

#ifdef DIGITAL_IN_CONTROLLER
		// Emergency-STOP polarity: {"task":"/state_act","estopPolarity":0|1}
		// 0 = asserted-LOW (idle HIGH), 1 = asserted-HIGH (idle LOW). Live + persisted.
		cJSON *estopPol = cJSON_GetObjectItemCaseSensitive(doc, "estopPolarity");
		if (estopPol != NULL)
		{
			DigitalInController::setEmergencyPolarity((int8_t)(estopPol->valueint ? 1 : 0));
		}
#endif

		cJSON *restart = cJSON_GetObjectItemCaseSensitive(doc, "restart");
		// assign default values to thhe variables
		if (restart != NULL)
		{ // {"task":"/state_act", "restart":1, "busrestart":1}
			// Cut CAN-bus power before rebooting so all slaves power-cycle with
			// the master; State::setup() restores power (pin LOW) after reboot.
			if (cJSON_GetObjectItemCaseSensitive(doc, "busrestart") != NULL && pinConfig.BUSPOWER_OFF_PIN >= 0)
			{
				log_i("Cutting CAN-bus power before restart");
				setBusPower(false);
				delay(200);
			}

			// {"task": "/state_act", "restart": 1}
			#ifdef I2C_MASTER
			i2c_master::reboot();
			#endif
			restartSoon();
		}

		cJSON *ota = cJSON_GetObjectItemCaseSensitive(doc, "ota");
		if (ota != NULL)
		{
			// {"task": "/state_act", "ota": 1}
			startOTA();
		}
		cJSON *reset = cJSON_GetObjectItemCaseSensitive(doc, "resetPrefs");
		if (reset != NULL)
		{
			log_i("resetPreferences");
			Preferences preferences;
			const char *prefNamespace = "UC2";
			preferences.begin(prefNamespace, false);
			preferences.clear();
			preferences.end();
			restartSoon();
		}
		return Reply::ok();
	}

	// {"task":"/state_get","qid":1}: what this board is. A host reads it first and
	// goes on only if "uc2" is its own protocol number.
	cJSON *get(cJSON *)
	{
		cJSON *doc = cJSON_CreateObject();
		cJSON_AddNumberToObject(doc, "uc2", UC2_PROTOCOL);
		cJSON_AddStringToObject(doc, "firmware", UC2_FW_VERSION);
		cJSON_AddStringToObject(doc, "image", UC2_IMAGE_TAG.name);
		cJSON_AddStringToObject(doc, "board", pinConfig.pindefName);
		cJSON_AddStringToObject(doc, "role", runtimeConfig.isMaster() ? "master" : runtimeConfig.isSlave() ? "node" : "standalone");
		if (runtimeConfig.hasCan())
		{
			// The node-id in use; it can differ from the image's own after a change over CAN
			cJSON_AddNumberToObject(doc, "node", runtimeConfig.canNodeId);
			cJSON_AddNumberToObject(doc, "node_default", NVSConfig::defaultNodeId());
		}
		uint8_t m[6] = {0};
		esp_efuse_mac_get_default(m);
		char mac[18];
		snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
		cJSON_AddStringToObject(doc, "mac", mac);
		cJSON_AddNumberToObject(doc, "uptime", (double)(esp_timer_get_time() / 1000000));
		cJSON_AddNumberToObject(doc, "heap", ESP.getFreeHeap());
		cJSON_AddNumberToObject(doc, "dropped", SerialProcess::droppedLines());
		if (pinConfig.BUSPOWER_OFF_PIN >= 0)
			cJSON_AddNumberToObject(doc, "power", getBusPower() ? 1 : 0);
#ifdef DIGITAL_IN_CONTROLLER
		if (pinConfig.pinEmergencyExit >= 0)
		{
			// "raw" is the live pin level: change the polarity (/state_act "estopPolarity")
			// until pressing the button makes "active" read 1.
			cJSON *estop = cJSON_AddObjectToObject(doc, "estop");
			cJSON_AddNumberToObject(estop, "active", DigitalInController::isEmergencyActive() ? 1 : 0);
			cJSON_AddNumberToObject(estop, "polarity", DigitalInController::getEmergencyPolarity());
			cJSON_AddNumberToObject(estop, "raw", DigitalInController::getEmergencyRaw());
		}
#endif
		return doc;
	}

	void printInfo()
	{
		if (isDEBUG)
			log_i("You can use this software by sending JSON strings, A full documentation can be found here:");
		if (isDEBUG)
			log_i("https://github.com/openUC2/UC2-REST/");
		// log_i("A first try can be: \{\"task\": \"/state_get\"");
	}

	void stopOTA()
	{
		ArduinoOTA.end();
		// turn off the wifi hotspot
		WiFi.softAPdisconnect(true);
		OTArunning = false;

	}

	void startOTA()
	{
		// Start a wifi hotspot using an SSID based on the ESPs MAC address with now password
		// and start an OTA server
		// This is a blocking function

		#if defined(I2C_MASTER)
		i2c_master::startOTA();
		#else

		// close any ongoing wifi connection
		WiFi.disconnect(true);

		// Generate SSID based on node ID or MAC address
		#ifdef CAN_BUS_ENABLED
		String ssid = "UC2-" + String(runtimeConfig.canNodeId, HEX);
		ssid.toUpperCase();
		#else
		uint8_t mac[6];
		esp_read_mac(mac, ESP_MAC_WIFI_STA);
		String ssid = "ESP32-" + String(mac[3], HEX) + String(mac[4], HEX) + String(mac[5], HEX);
		ssid.toUpperCase();
		#endif

		// Start the Wi-Fi access point
		WiFi.softAP(ssid.c_str());
		IPAddress IP = WiFi.softAPIP();
		log_i("OTA server started on %s", IP.toString().c_str());

		// Set up mDNS responder for local hostname resolution
		if (!MDNS.begin("esp32"))
		{
			log_e("Error starting mDNS");
			return;
		}
		log_i("mDNS responder started");

		// Configure and start OTA server
		ArduinoOTA.onStart([]()
						   {
        String type;
        if (ArduinoOTA.getCommand() == U_FLASH)
            type = "sketch";
        else
            type = "filesystem";
        log_i("Start updating %s", type.c_str()); });

		ArduinoOTA.onEnd([]()
						 { log_i("End"); });

		ArduinoOTA.onError([](ota_error_t error)
						   { log_e("OTA error %u", (unsigned)error); });

		ArduinoOTA.begin();
		log_i("OTA server started");

		// Blocking loop to handle OTA updates
		long cTime = millis();
		while (true)
		{
			ArduinoOTA.handle();
			delay(100);
			if (millis() - cTime > 30000)
			{
				log_i("Timeout, stopping OTA");
				break;
			}
		}
		log_i("No OTA for this device");
		#endif
		OTArunning = true;
	}

	cJSON *getModules()
	{
		cJSON *doc = cJSON_CreateObject();
		cJSON *mod = cJSON_CreateObject();
		cJSON_AddItemToObject(doc, key_modules, mod);
#ifdef LED_CONTROLLER
		cJSON_AddItemToObject(mod, keyLed, cJSON_CreateNumber(pinConfig.LED_PIN >= 0));
#endif
#ifdef MOTOR_CONTROLLER
		cJSON_AddItemToObject(mod, key_motor, cJSON_CreateNumber(pinConfig.MOTOR_ENABLE >= 0));
#endif
#ifdef GPIO_CONTROLLER
		cJSON_AddItemToObject(mod, key_gpio, cJSON_CreateNumber((pinConfig.GPIO_PIN_1 >= 0 || pinConfig.GPIO_PIN_2 >= 0 || pinConfig.GPIO_PIN_3 >= 0)));
#endif
#ifdef MESSAGE_CONTROLLER
		cJSON_AddItemToObject(mod, key_message, cJSON_CreateNumber(1));
#endif
#ifdef HOME_MOTOR
		cJSON_AddItemToObject(mod, key_home, cJSON_CreateNumber((pinConfig.DIGITAL_IN_1 >= 0 || pinConfig.DIGITAL_IN_2 >= 0 || pinConfig.DIGITAL_IN_3 >= 0)));
#endif
		cJSON_AddItemToObject(mod, key_analogin, cJSON_CreateNumber((pinConfig.analogin_PIN_0 >= 0 || pinConfig.analogin_PIN_1 >= 0 || pinConfig.analogin_PIN_2 >= 0 || pinConfig.analogin_PIN_3 >= 0)));
		cJSON_AddItemToObject(mod, key_pid, cJSON_CreateNumber((pinConfig.pid1 >= 0 || pinConfig.pid2 >= 0 || pinConfig.pid3 >= 0)));
		cJSON_AddItemToObject(mod, key_laser, cJSON_CreateNumber((pinConfig.LASER_1 >= 0 || pinConfig.LASER_2 >= 0 || pinConfig.LASER_3 >= 0)));
		cJSON_AddItemToObject(mod, key_dac, cJSON_CreateNumber((pinConfig.dac_fake_1 >= 0 || pinConfig.dac_fake_2 >= 0)));
		cJSON_AddItemToObject(mod, key_analogout, cJSON_CreateNumber((pinConfig.analogout_PIN_1 >= 0 || pinConfig.analogout_PIN_2 >= 0 || pinConfig.analogout_PIN_3 >= 0)));
		cJSON_AddItemToObject(mod, key_digitalout, cJSON_CreateNumber((pinConfig.DIGITAL_OUT_1 >= 0 || pinConfig.DIGITAL_OUT_2 >= 0 || pinConfig.DIGITAL_OUT_3 >= 0)));
		cJSON_AddItemToObject(mod, key_digitalin, cJSON_CreateNumber((pinConfig.DIGITAL_IN_1 >= 0 || pinConfig.DIGITAL_IN_2 >= 0 || pinConfig.DIGITAL_IN_3 >= 0)));
#ifdef SCANNER_CONTROLLER
		cJSON_AddItemToObject(mod, key_scanner, cJSON_CreateNumber(1));
#endif
		// Strobed sweep capability (hosts fall back to free-running scans without these keys)
#ifdef LASER_CONTROLLER
		cJSON_AddItemToObject(mod, "strobe", cJSON_CreateNumber(1));
#endif
#if defined(STAGE_SCAN) && defined(MOTOR_CONTROLLER)
		cJSON_AddItemToObject(mod, "strobesweep", cJSON_CreateNumber(1));
#endif
#ifdef DISPLAY_CONTROLLER
		cJSON_AddItemToObject(mod, "display", cJSON_CreateNumber(1));
#endif

		return doc;
	}
}
