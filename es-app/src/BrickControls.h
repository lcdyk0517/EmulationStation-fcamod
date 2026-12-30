#pragma once

#include <string>

namespace HardwareInfo { struct GovernorControl; }

namespace BrickControls
{
	bool available();
	bool horizontalSlider();
	bool hasLights();
	bool hasStick();
	bool configure();
	bool managesGovernors();
	std::string configuredGovernor(const HardwareInfo::GovernorControl& control);
	bool setGovernor(const HardwareInfo::GovernorControl& control, const std::string& value);
	void stop();
}
