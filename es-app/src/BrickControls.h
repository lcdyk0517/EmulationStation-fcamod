#pragma once

namespace BrickControls
{
	bool available();
	bool hasLights();
	bool hasStick();
	bool configure();
	bool managesGovernors();
	void stop();
}
