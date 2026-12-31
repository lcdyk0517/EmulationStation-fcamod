#pragma once

#include <string>

namespace HardwareInfo { struct GovernorControl; }

namespace TspsControls
{
	bool isSmartProS();
	bool available();
	bool hasLights();
	bool hasFan();
	bool canSwitchFan();
	bool managesFan();
	std::string fanMode();
	bool setFanMode(const std::string& mode);
	unsigned customRgb(const std::string& key);
	bool previewRgb(const std::string& key, unsigned rgb);
	bool configure();
	bool managesGovernors();
	std::string configuredGovernor(const HardwareInfo::GovernorControl& control);
	bool setGovernor(const HardwareInfo::GovernorControl& control, const std::string& value);
	void stop();
}
