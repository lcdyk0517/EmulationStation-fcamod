#include "GuiSystemInformation.h"
#include "SystemConf.h"
#include "components/SwitchComponent.h"
#include "ThemeData.h"
#include "ApiSystem.h"
#include "views/UIModeController.h"



static std::string trimCopy(std::string v)
{
	while (!v.empty() && (v.front() == ' ' || v.front() == '\t' || v.front() == '\r' || v.front() == '\n'))
		v.erase(v.begin());
	while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r' || v.back() == '\n'))
		v.pop_back();
	return v;
}

static void getVulkanDriverInfo(std::string& driverName, std::string& driverVersion, std::string& apiVersion)
{
	FILE* pipe = popen("vulkaninfo --summary 2>/dev/null", "r");
	if (pipe == nullptr)
		return;
	char buffer[1024];
	while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
	{
		std::string line(buffer);
		auto eq = line.find('=');
		if (eq == std::string::npos)
			continue;
		std::string key = trimCopy(line.substr(0, eq));
		std::string val = trimCopy(line.substr(eq + 1));
		if (driverName.empty() && key == "driverName")
			driverName = val;
		else if (driverVersion.empty() && key == "driverInfo")
			driverVersion = val;
		else if (apiVersion.empty() && key == "apiVersion")
			apiVersion = val;
	}
	pclose(pipe);

	if (!driverVersion.empty())
	{
		auto dot1 = driverVersion.find('.');
		if (dot1 != std::string::npos)
		{
			auto dot2 = driverVersion.find('.', dot1 + 1);
			if (dot2 != std::string::npos)
				driverVersion = driverVersion.substr(0, dot2);
		}
	}
}

GuiSystemInformation::GuiSystemInformation(Window* window) : GuiSettings(window, _("INFORMATION").c_str())
{
	auto theme = ThemeData::getMenuTheme();
	std::shared_ptr<Font> font = theme->Text.font;
	unsigned int color = theme->Text.color;

	bool warning = ApiSystem::getInstance()->isFreeSpaceLimit();

	addGroup(_("INFORMATION"));

	addWithLabel(_("VERSION"), std::make_shared<TextComponent>(window, ApiSystem::getInstance()->getVersion(), font, color));
	addWithLabel(_("USER DISK USAGE"), std::make_shared<TextComponent>(window, ApiSystem::getInstance()->getFreeSpaceUserInfo(), font, warning ? 0xFF0000FF : color));
	addWithLabel(_("SYSTEM DISK USAGE"), std::make_shared<TextComponent>(window, ApiSystem::getInstance()->getFreeSpaceSystemInfo(), font, color));

	#ifndef WIN32
		std::string path = "/media";
		for (const auto & entry : Utils::FileSystem::getDirContent(path)) {
			if (entry != "/media/SHARE" && entry != "/media/BATOCERA") {
				addWithLabel(_("DISK USAGE") + " " + entry, std::make_shared<TextComponent>(window, ApiSystem::getInstance()->getFreeSpaceInfo(entry), font, warning ? 0xFF0000FF : color));
			}
		}
	#endif

	std::vector<std::string> infos = ApiSystem::getInstance()->getSystemInformations();
	if (infos.size() > 0)
	{
		addGroup(_("SYSTEM"));

		for (auto info : infos)
		{
			std::vector<std::string> tokens = Utils::String::split(info, ':');
			if (tokens.size() >= 2)
			{
				// concatenat the ending words
				std::string vname;
				for (unsigned int i = 1; i < tokens.size(); i++)
				{
					if (i > 1)
					{
						if (tokens.at(0).find("NETWORK IP ADDRESS"))
							vname += ":";
						else
							vname += " ";
					}
					vname += tokens.at(i);
				}

				addWithLabel(_(tokens.at(0).c_str()), std::make_shared<TextComponent>(window, vname, font, color));
			}
		}
	}

	addGroup(_("VIDEO DRIVER"));
	for (auto info : Renderer::getDriverInformation())
		addWithLabel(_(info.first.c_str()), std::make_shared<TextComponent>(window, info.second, font, color));

	std::string vkName, vkVersion, vkApi;
	getVulkanDriverInfo(vkName, vkVersion, vkApi);
	if (!vkName.empty())
		addWithLabel(_("Vulkan Driver Name"), std::make_shared<TextComponent>(window, vkName, font, color));
	if (!vkVersion.empty())
		addWithLabel(_("Vulkan Driver Version"), std::make_shared<TextComponent>(window, vkVersion, font, color));
	if (!vkApi.empty())
		addWithLabel(_("Vulkan API Version"), std::make_shared<TextComponent>(window, vkApi, font, color));
}
