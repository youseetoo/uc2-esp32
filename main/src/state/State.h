#pragma once
#include "cJSON.h"



namespace State
{
	static bool isDEBUG = false;

	// timing variables
	static unsigned long startMillis;
	static unsigned long currentMillis;
	static bool OTArunning = false;
	cJSON *act(cJSON * ob);
	cJSON *  get(cJSON *  ob);
	cJSON *getModules();

	void setup();
	void printInfo();

	void restartSoon(); // in 0.3 s, so that the reply still leaves

	// CAN-bus power control (BUSPOWER_OFF_PIN gate; HIGH = OFF, LOW = ON).
	// Default ON at boot. Exposed via /state_act {"power":0|1} and /state_get.
	// setBusPower is also called by the E-stop handler to cut all slave power.
	void setBusPower(bool on);
	bool getBusPower();

	void startOTA();
	void stopOTA();
};
