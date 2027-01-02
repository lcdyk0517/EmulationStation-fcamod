#include <string>
#include "DisplayPanelControl.h"

#include "Log.h"
#include "utils/FileSystemUtil.h"
#include "utils/StringUtil.h"
#include <cstdio>
#include <cstdlib>
static std::string getShOutput(const std::string& mStr)
{
    std::string result;
    FILE* pipe = popen(mStr.c_str(), "r");
    if (pipe == nullptr) return result;
    char buffer[256];
    while (fgets(buffer, sizeof(buffer), pipe) != NULL) result += buffer;
    pclose(pipe);
    while (!result.empty() && (result.back() == '\n' || result.back() == '\r')) result.pop_back();
    return result;
}
static bool executeSystemScript(const std::string& command) { return system(command.c_str()) == 0; }

#include <cstring>


#define BACKLIGHT_BUFFER_SIZE 127
const char* BACKLIGHT_BRIGHTNESS_NAME = "/sys/class/backlight/backlight/brightness";
const char* BACKLIGHT_BRIGHTNESS_MAX_NAME = "/sys/class/backlight/backlight/max_brightness";
const char* ACTUAL_BRIGHTNESS_MAX_NAME = "/sys/devices/platform/backlight/backlight/backlight/actual_brightness";
const char* BRIGHTNESSCTL_PATH = "/usr/bin/brightnessctl";

const char* PANEL_DRM_TOOL_PATH = "/usr/local/bin/panel_drm_tool";

const char* GET_COMMAND_TEMPLATE_P1 = "sudo /usr/local/bin/panel_drm_tool list | grep -A 9 133 | grep ";
const char* GET_COMMAND_TEMPLATE_P2 = " | awk -F ' = ' '{print $2}'";
const char* SET_COMMAND_TEMPLATE = "sudo /usr/local/bin/panel_drm_tool set /dev/dri/card0 133 ";

std::weak_ptr<DisplayPanelControl> DisplayPanelControl::sInstance;


DisplayPanelControl::DisplayPanelControl()
{
	mExistPanelDrmTool = false;
	init();
	LOG(LogInfo) << "DisplayPanelControl::DisplayPanelControl() - Initialized, command '" << BRIGHTNESSCTL_PATH << "' exist: " << (mExistBrightnessctl ? "true" : "false");
	LOG(LogInfo) << "DisplayPanelControl::DisplayPanelControl() - Initialized, command '" << PANEL_DRM_TOOL_PATH << "' exist: " << (mExistPanelDrmTool ? "true" : "false");
}

DisplayPanelControl::~DisplayPanelControl()
{
	//set original volume levels for system
	//setVolume(originalVolume);

	deinit();
	LOG(LogInfo) << "DisplayPanelControl::DisplayPanelControl() - Deinitialized";
}

std::shared_ptr<DisplayPanelControl> & DisplayPanelControl::getInstance()
{
	//check if an DisplayPanelControl instance is already created, if not create one
	static std::shared_ptr<DisplayPanelControl> sharedInstance = sInstance.lock();
	if (sharedInstance == nullptr) {
		sharedInstance.reset(new DisplayPanelControl);
		sInstance = sharedInstance;
	}
	return sharedInstance;
}

void DisplayPanelControl::init()
{
	//initialize audio mixer interface
	mExistBrightnessctl = Utils::FileSystem::exists(BRIGHTNESSCTL_PATH);
	mExistPanelDrmTool = Utils::FileSystem::exists(PANEL_DRM_TOOL_PATH);
}

void DisplayPanelControl::deinit()
{
	mExistPanelDrmTool = false;
}

int DisplayPanelControl::checkValue(int value)
{
	int checked_value = 50;
	if (value < 1)
		return 1;

	if (value > 100)
		return 100;
	
	return value;
}

// sysfs reports a page-sized file even for a single digit. Read the
// value directly so the 40 ms status poll does not spawn a shell.
static int readBacklightValue(const char* path)
{
	auto file = std::fopen(path, "r");
	if (!file)
		return -1;

	int value;
	const bool ok = std::fscanf(file, "%d", &value) == 1;
	std::fclose(file);
	return ok ? value : -1;
}

int DisplayPanelControl::getBrightness()
{
	int value = readBacklightValue(BACKLIGHT_BRIGHTNESS_NAME);
	if (value < 0)
		value = readBacklightValue(ACTUAL_BRIGHTNESS_MAX_NAME);
	if (value >= 0)
		return value;
	return mExistBrightnessctl ? std::atoi(getShOutput(std::string(BRIGHTNESSCTL_PATH) + " g").c_str()) : 0;
}

int DisplayPanelControl::getMaxBrightness() const
{
	int maximum = readBacklightValue(BACKLIGHT_BRIGHTNESS_MAX_NAME);
	if (maximum > 0)
		return maximum;
	return mExistBrightnessctl ? std::atoi(getShOutput(std::string(BRIGHTNESSCTL_PATH) + " m").c_str()) : 0;
}

int DisplayPanelControl::getBrightnessLevel()
{
	const int maximum = getMaxBrightness();
	if (maximum <= 0)
		return 0;
	const int value = getBrightness();
	if (value <= 0)
		return 0;
	if (value >= maximum)
		return 100;
	return (int)((100LL * value + maximum / 2) / maximum);
}

void DisplayPanelControl::setBrightnessLevel(int brightness_level)
{
	bool setted = false;
	if (mExistBrightnessctl)
		setted = executeSystemScript(std::string(BRIGHTNESSCTL_PATH).append(" s ").append(std::to_string(brightness_level)).append("% &"));

	if (!setted)
	{
		if (brightness_level < 5)
			brightness_level = 5;

		if (brightness_level > 100)
			brightness_level = 100;

		int fd,
				max = 255;
		char buffer[BACKLIGHT_BUFFER_SIZE + 1];
		ssize_t count;

		fd = open(BACKLIGHT_BRIGHTNESS_MAX_NAME, O_RDONLY);
		if (fd < 0)
			return;

		memset(buffer, 0, BACKLIGHT_BUFFER_SIZE + 1);

		count = read(fd, buffer, BACKLIGHT_BUFFER_SIZE);
		if (count > 0)
			max = atoi(buffer);

		close(fd);

		if (max == 0)
			return;

		fd = open(BACKLIGHT_BRIGHTNESS_NAME, O_WRONLY);
		if (fd < 0)
			return;

		float percent = (brightness_level / 100.0f * (float)max) + 0.5f;
		sprintf(buffer, "%d\n", (uint32_t)percent);

		count = write(fd, buffer, strlen(buffer));
		if (count < 0)
			LOG(LogError) << "Platform::saveBrightnessLevel failed";
		else
			setted = true;

		close(fd);
	}
}

std::string DisplayPanelControl::getCommnad(const std::string property)
{
	return std::string(GET_COMMAND_TEMPLATE_P1).append(property).append(GET_COMMAND_TEMPLATE_P2);
}

std::string DisplayPanelControl::setCommnad(const std::string property, int value)
{
	return std::string(SET_COMMAND_TEMPLATE).append(property).append(" ").append(std::to_string(value));
}

void DisplayPanelControl::setGammaLevel(int gammaLevel)
{
	if (!mExistPanelDrmTool)
		return;

	executeSystemScript(setCommnad("brightness", checkValue(gammaLevel)));
}

int DisplayPanelControl::getGammaLevel()
{
	if (!mExistPanelDrmTool)
		return 50;

	return checkValue(std::atoi( getShOutput(getCommnad("brightness")).c_str() ));
}

void DisplayPanelControl::setContrastLevel(int contrastLevel)
{
	if (!mExistPanelDrmTool)
		return;

	executeSystemScript(setCommnad("contrast", checkValue(contrastLevel)));
}

int DisplayPanelControl::getContrastLevel()
{
	if (!mExistPanelDrmTool)
		return 50;

	return checkValue(std::atoi( getShOutput(getCommnad("contrast")).c_str() ));
}

void DisplayPanelControl::setSaturationLevel(int saturationLevel)
{
	if (!mExistPanelDrmTool)
		return;

	executeSystemScript(setCommnad("saturation", checkValue(saturationLevel)));
}

int DisplayPanelControl::getSaturationLevel()
{
	if (!mExistPanelDrmTool)
		return 50;

	return checkValue(std::atoi( getShOutput(getCommnad("saturation")).c_str() ));
}

void DisplayPanelControl::setHueLevel(int hueLevel)
{
	if (!mExistPanelDrmTool)
		return;

	executeSystemScript(setCommnad("hue", checkValue(hueLevel)));
}

int DisplayPanelControl::getHueLevel()
{
	if (!mExistPanelDrmTool)
		return 50;

	return checkValue(std::atoi( getShOutput(getCommnad("hue")).c_str() ));
}

void DisplayPanelControl::resetDisplayPanelSettings()
{
	if (!mExistPanelDrmTool)
		return;
	
	setGammaLevel(50);
	setContrastLevel(50);
	setSaturationLevel(50);
	setHueLevel(50);
}

bool DisplayPanelControl::isAvailable()
{
	return true;
}
