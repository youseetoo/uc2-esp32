#include "MotorJsonParser.h"
#include "cJsonTool.h"
#include "FocusMotor.h"
#include "Motion.h"
#include "../serial/Reply.h"
#ifdef CAN_CONTROLLER_CANOPEN
#include "../canopen/CANopenModule.h"
#include "../canopen/UC2_OD_Indices.h"
#endif
#ifdef AXIS_CONTROLLER
#include "../axis/AxisController.h"
#include "../axis/EncoderMonitor.h"
#endif

namespace MotorJsonParser
{
	typedef UC2::RouteEntry Route;

	static cJSON *silent(int axis, const Route &route)
	{
		return Reply::refuse(Reply::UNREACHABLE, "axis %d: node %u did not answer", axis, route.nodeId);
	}

	static cJSON *onlyThere(const char *key, int axis, const Route &route)
	{
		return Reply::refuse(Reply::BAD_REQUEST, "axis %d: \"%s\" goes to the USB port of its motor board, node %u",
							 axis, key, route.nodeId);
	}

	// {"isen":1}: the drivers of all motors
	static cJSON *setEnable(bool enable)
	{
		FocusMotor::setEnable(enable);
#ifdef CAN_CONTROLLER_CANOPEN
		for (int axis = 0; axis < MOTOR_AXIS_COUNT; axis++)
		{
			const Route *route = Motion::routeOf(axis);
			if (route && route->where == Route::REMOTE &&
				!CANopenModule::writeSDO_u8(route->nodeId, UC2_OD::MOTOR_ENABLE, route->subAxis + 1, enable ? 1 : 0))
				return silent(axis, *route);
		}
#endif
		return nullptr;
	}

	// {"setpos":{"steppers":[{"stepperid":1,"posval":0}]}}
	static cJSON *setPosition(cJSON *s, int axis, const Route &route)
	{
		cJSON *position = cJSON_GetObjectItemCaseSensitive(s, "posval");
		if (route.where != Route::LOCAL)
			return onlyThere("setpos", axis, route);
		if (!cJSON_IsNumber(position))
			return Reply::refuse(Reply::BAD_REQUEST, "axis %d: \"setpos\" needs a \"posval\"", axis);
		FocusMotor::Hold hold;
		FocusMotor::setPosition(static_cast<Stepper>(axis), position->valueint);
		return nullptr;
	}

	// {"setdir":{"steppers":[{"stepperid":1,"dir":1}]}}: 1 turns the axis round
	static cJSON *setDirection(cJSON *s, int axis, const Route &route)
	{
		if (route.where != Route::LOCAL)
			return onlyThere("setdir", axis, route);
		if (!cJSON_HasObjectItem(s, "dir"))
			return Reply::refuse(Reply::BAD_REQUEST, "axis %d: \"setdir\" needs a \"dir\"", axis);
		const bool inverted = cJsonTool::getJsonBool(s, "dir");
		FocusMotor::getData()[axis]->directionPinInverted = inverted;
		Preferences preferences;
		preferences.begin("UC2", false);
		preferences.putBool(("dirInv" + String(axis)).c_str(), inverted);
		preferences.end();
		return nullptr;
	}

	// The end switches of an axis. When one closes while the axis moves, the axis stops and
	// can then only move away from it, or be homed.
	// {"hardlimits":{"steppers":[{"stepperid":1,"enabled":1,"polarity":1}]}}  polarity: level of the pressed
	//   switch; without it the level stays as it is
	// {"hardlimits":{"steppers":[{"stepperid":1,"clear":1}]}}  frees the locked direction
	static cJSON *setHardLimit(cJSON *s, int axis, const Route &route)
	{
		const bool clear = cJsonTool::getJsonBool(s, "clear");
		const bool enabled = cJsonTool::getJsonBool(s, "enabled", true);
		const bool keepPolarity = !cJSON_HasObjectItem(s, "polarity");
		const bool polarity = keepPolarity ? FocusMotor::getData()[axis]->hardLimitPolarity
										   : cJsonTool::getJsonBool(s, "polarity");
#ifdef CAN_CONTROLLER_CANOPEN
		if (route.where == Route::REMOTE)
		{
			const uint8_t sub = route.subAxis + 1;
			const bool taken =
				clear ? CANopenModule::writeSDO_u8(route.nodeId, UC2_OD::HARDLIMIT_COMMAND, sub, 1)
					  : (keepPolarity || CANopenModule::writeSDO_u8(route.nodeId, UC2_OD::HARDLIMIT_POLARITY, sub, polarity ? 1 : 0)) &&
							CANopenModule::writeSDO_u8(route.nodeId, UC2_OD::HARDLIMIT_ENABLED, sub, enabled ? 1 : 0);
			return taken ? nullptr : silent(axis, route);
		}
#endif
		if (clear)
			FocusMotor::clearHardLimitTriggered(axis);
		else
			FocusMotor::setHardLimit(axis, enabled, polarity);
		return nullptr;
	}

	// The gamepad is connected to this board, so its settings stay here, whichever board
	// has the motor.
	// {"joystickdir":{"steppers":[{"stepperid":1,"inverted":1}]}}
	static cJSON *setJoystickDirection(cJSON *s, int axis, const Route &)
	{
		const bool inverted = cJsonTool::getJsonBool(s, "inverted");
		FocusMotor::getData()[axis]->joystickDirectionInverted = inverted;
		Preferences preferences;
		preferences.begin("UC2", false);
		preferences.putBool(("joyDir" + String(axis)).c_str(), inverted);
		preferences.end();
		return nullptr;
	}

	// {"speedmult":{"steppers":[{"stepperid":1,"multiplier":75}]}}, as JoystickRouter::act() of the USB bridge
	static cJSON *setJoystickSpeed(cJSON *s, int axis, const Route &)
	{
		cJSON *multiplier = cJSON_GetObjectItemCaseSensitive(s, "multiplier");
		if (!cJSON_IsNumber(multiplier))
			return Reply::refuse(Reply::BAD_REQUEST, "axis %d: \"speedmult\" needs a \"multiplier\"", axis);
		FocusMotor::getData()[axis]->joystickSpeedMultiplier = (float)multiplier->valuedouble;
		Preferences preferences;
		preferences.begin("UC2", false);
		preferences.putFloat(("joySpd" + String(axis)).c_str(), (float)multiplier->valuedouble);
		preferences.end();
		return nullptr;
	}

	static const struct
	{
		const char *key;
		cJSON *(*set)(cJSON *stepper, int axis, const Route &route);
	} PER_AXIS[] = {{"setpos", setPosition},
					{"setdir", setDirection},
					{"hardlimits", setHardLimit},
					{"joystickdir", setJoystickDirection},
					{"speedmult", setJoystickSpeed}};

	cJSON *settings(cJSON *request, bool &done)
	{
		if (cJSON_HasObjectItem(request, "isenauto"))
		{
			done = true;
			FocusMotor::setAutoEnable(cJsonTool::getJsonBool(request, "isenauto"));
		}
		if (cJSON_HasObjectItem(request, "joysticklock")) // 1: the gamepad moves nothing until 0 or a restart
		{
			done = true;
			Motion::lockGamepad(cJsonTool::getJsonBool(request, "joysticklock"));
		}
		if (cJSON_HasObjectItem(request, "isen"))
		{
			done = true;
			if (cJSON *refusal = setEnable(cJsonTool::getJsonBool(request, "isen")))
				return refusal;
		}
		for (const auto &setting : PER_AXIS)
		{
			cJSON *group = cJSON_GetObjectItemCaseSensitive(request, setting.key);
			if (group == nullptr)
				continue;
			done = true;
			cJSON *s = nullptr;
			cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(group, "steppers"))
			{
				const int axis = cJsonTool::getJsonInt(s, "stepperid", -1);
				const Route *route = Motion::routeOf(axis);
				if (route == nullptr)
					return Reply::refuse(Reply::BAD_REQUEST, "there is no axis %d", axis);
				if (cJSON *refusal = setting.set(s, axis, *route))
					return refusal;
			}
		}
		return nullptr;
	}

	cJSON *closedLoop(cJSON *s, int axis, const Route &route, bool &done)
	{
		const int calibrate = cJsonTool::getJsonInt(s, "calibrate"); // 1: run the calibration of the encoder
		const int mode = cJsonTool::getJsonInt(s, "axismode", -1);	 // 0 open loop, 1 monitor, 2 correct, 3 servo
		const int reset = cJsonTool::getJsonInt(s, "axisreset");	 // 1 trust the encoder, 2 trust the steps, 3 home again
		const int monitor = cJsonTool::getJsonInt(s, "encmonitor", -1); // ms between the events "encoder", 0 = off
		const int table = cJsonTool::getJsonInt(s, "enctable");		 // n points out and back for the event "encoder_table"
		for (const char *key : {"calibrate", "axismode", "axisreset", "encmonitor", "enctable"})
			done = done || cJSON_HasObjectItem(s, key);
		if (!done)
			return nullptr;
		if (mode > 3 || reset < 0 || reset > 3)
			return Reply::refuse(Reply::BAD_REQUEST, "axis %d: \"axismode\" is 0 to 3 and \"axisreset\" 1 to 3", axis);
#ifdef CAN_CONTROLLER_CANOPEN
		if (route.where == Route::REMOTE)
		{
			const uint8_t node = route.nodeId;
			const uint8_t sub = route.subAxis + 1;
			if (monitor >= 0 || table > 0)
				return onlyThere("encmonitor and enctable", axis, route);
			const bool taken =
				(mode < 0 || CANopenModule::writeSDO_u8(node, UC2_OD::AXIS_MODE, sub, (uint8_t)mode)) &&
				(reset == 0 || CANopenModule::writeSDO_u8(node, UC2_OD::AXIS_RESET, sub, (uint8_t)reset)) &&
				(calibrate == 0 || CANopenModule::writeSDO_u8(node, UC2_OD::AXIS_CALIBRATE, sub, 1));
			return taken ? nullptr : silent(axis, route);
		}
#endif
#ifdef AXIS_CONTROLLER
		// Requests: the main loop runs them
		if (mode >= 0)
			AxisController::requestMode(axis, (uint8_t)mode);
		if (reset > 0)
			AxisController::requestReset(axis, (uint8_t)(reset - 1));
		if (calibrate != 0)
			AxisController::requestCalibration(axis);
		if (monitor >= 0)
			EncoderMonitor::setPeriod(axis, (uint32_t)monitor);
		if (table > 0)
			AxisController::requestEncoderTable(axis, table, cJsonTool::getJsonInt(s, "tablestep", 500),
												cJsonTool::getJsonInt(s, "tablespeed", 2000));
		return nullptr;
#else
		return Reply::refuse(Reply::BAD_REQUEST, "axis %d has no closed loop", axis);
#endif
	}
}
