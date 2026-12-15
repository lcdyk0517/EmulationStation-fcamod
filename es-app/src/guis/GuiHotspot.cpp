#include "guis/GuiHotspot.h"

#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "components/OptionListComponent.h"
#include "components/SwitchComponent.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiTextEditPopupKeyboard.h"
#include "LocaleES.h"
#include "Log.h"
#include "Window.h"
#include "guis/arkos4clone/ArkOSUtil.h"

namespace
{
const char* HOTSPOT_CMD = "sudo /usr/local/bin/hotspot-manager.sh";

std::string field(const std::string& text, const std::string& key)
{
	const std::string prefix = key + "=";
	size_t pos = 0;
	while (pos <= text.size())
	{
		const size_t end = text.find('\n', pos);
		const std::string line = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
		if (line.compare(0, prefix.size(), prefix) == 0)
			return line.substr(prefix.size());
		if (end == std::string::npos)
			break;
		pos = end + 1;
	}
	return {};
}

int number(const std::string& text, const std::string& key)
{
	const std::string value = field(text, key);
	if (value.empty())
		return 0;
	return std::atoi(value.c_str());
}

std::string quote(const std::string& value)
{
	std::string out = "\"";
	for (const char c : value)
	{
		if (c == '"' || c == '\\')
			out += '\\';
		out += c;
	}
	out += '"';
	return out;
}

std::vector<std::string> splitLines(const std::string& text)
{
	std::vector<std::string> out;
	std::istringstream in(text);
	std::string line;
	while (std::getline(in, line))
	{
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (!line.empty())
			out.push_back(line);
	}
	return out;
}

std::vector<std::string> splitTabs(const std::string& line)
{
	std::vector<std::string> out;
	size_t pos = 0;
	while (pos <= line.size())
	{
		const size_t end = line.find('\t', pos);
		out.push_back(line.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
		if (end == std::string::npos)
			break;
		pos = end + 1;
	}
	return out;
}

std::string hotspotError()
{
	std::string out = getShOutput("tail -n 6 /tmp/es_hotspot.log 2>/dev/null");
	if (out.empty())
		return std::string(_("HOTSPOT FAILED"));
	return std::string(_("HOTSPOT FAILED")) + "\n" + out;
}

void showError(Window* window)
{
	window->pushGui(new GuiMsgBox(window, hotspotError(), _("OK"), nullptr, ICON_ERROR));
}
}

GuiHotspot::GuiHotspot(Window* window)
	: GuiSettings(window, _("HOTSPOT MANAGEMENT"))
{
	load();
}

GuiHotspot::State GuiHotspot::readState() const
{
	State s;
	const std::string status = getShOutput(std::string(HOTSPOT_CMD) + " status 2>/dev/null");
	const std::string config = getShOutput(std::string(HOTSPOT_CMD) + " config 2>/dev/null");

	s.enabled = field(status, "enabled") == "1";
	s.iface = field(status, "iface");
	s.ip = field(status, "ip");
	s.clients = number(status, "clients");
	s.ssid = field(config, "ssid");
	if (s.ssid.empty())
		s.ssid = field(status, "ssid");
	s.password = field(config, "password");
	s.security = field(config, "security");
	if (s.security.empty())
		s.security = field(status, "security");
	if (s.security.empty())
		s.security = "wpa2";
	if (s.iface.empty())
		s.iface = "ap0";
	return s;
}

void GuiHotspot::load()
{
	mState = readState();

	std::string status = std::string(_("STATUS")) + ": " + (mState.enabled ? _("ON") : _("OFF"));
	if (mState.enabled)
	{
		status += "  " + mState.ssid + "  " + std::to_string(mState.clients) + " " + _("CLIENTS");
	}
	addEntry(status, false, nullptr);

	auto enabled = std::make_shared<SwitchComponent>(mWindow);
	enabled->setState(mState.enabled);
	enabled->setOnChangedCallback([this, enabled]
	{
		if (enabled->getState())
		{
			if (mState.security != "open" && mState.password.empty())
			{
				enabled->setState(false);
				mWindow->pushGui(new GuiMsgBox(mWindow, _("SET A HOTSPOT PASSWORD FIRST"), _("OK")));
				return;
			}
			const int rc = system((std::string(HOTSPOT_CMD) +
				" start >/tmp/es_hotspot.log 2>&1").c_str());
			if (rc != 0)
			{
				enabled->setState(false);
				showError(mWindow);
				return;
			}
			started();
		}
		else
		{
			system((std::string(HOTSPOT_CMD) + " stop >/tmp/es_hotspot.log 2>&1").c_str());
			stopped();
		}
	});
	addWithLabel(_("ENABLE HOTSPOT"), enabled);

	addEntry(std::string(_("HOTSPOT SSID")) + ": " +
		(mState.ssid.empty() ? std::string(_("NOT SET")) : mState.ssid),
		true, [this] { editSsid(); }, "iconNetwork");

	addEntry(std::string(_("HOTSPOT PASSWORD")) + ": " +
		(mState.password.empty() ? std::string(_("NOT SET")) : std::string("********")),
		true, [this] { editPassword(); }, "iconNetwork");

	auto security = std::make_shared<OptionListComponent<std::string>>(mWindow, _("ENCRYPTION"), false);
	security->add(_("WPA2"), "wpa2", mState.security == "wpa2");
	security->add(_("WPA2 + WPA3"), "wpa2/wpa3", mState.security == "wpa2/wpa3");
	security->add(_("OPEN NETWORK"), "open", mState.security == "open");
	if (mState.security != "wpa2" && mState.security != "wpa2/wpa3" && mState.security != "open")
		security->selectFirstItem();
	security->setSelectedChangedCallback([this](const std::string& value)
	{
		saveSettings(mState.ssid, mState.password, value);
	});
	addWithLabel(_("ENCRYPTION"), security);

	addEntry(_("CONNECTED DEVICES"), true, [this] {
		mWindow->pushGui(new GuiHotspotClients(mWindow));
	}, "iconNetwork");

	addEntry(_("REFRESH"), true, [this] { reload(); }, "iconRefresh");
}

void GuiHotspot::reload()
{
	Window* window = mWindow;
	window->pushGui(new GuiHotspot(window));
	close();
}

void GuiHotspot::editSsid()
{
	mWindow->pushGui(new GuiTextEditPopupKeyboard(mWindow, _("HOTSPOT SSID"), mState.ssid,
		[this](const std::string& value)
		{
			if (value.empty())
			{
				mWindow->pushGui(new GuiMsgBox(mWindow, _("HOTSPOT SSID CANNOT BE EMPTY"), _("OK")));
				return;
			}
			saveSettings(value, mState.password, mState.security);
		}, false));
}

void GuiHotspot::editPassword()
{
	mWindow->pushGui(new GuiTextEditPopupKeyboard(mWindow, _("HOTSPOT PASSWORD"), mState.password,
		[this](const std::string& value)
		{
			saveSettings(mState.ssid, value, mState.security);
		}, false));
}

void GuiHotspot::saveSettings(const std::string& ssid, const std::string& password, const std::string& security)
{
	const std::string cmd = std::string(HOTSPOT_CMD) + " save " + quote(ssid) + " " +
		quote(password) + " " + quote(security) + " >/tmp/es_hotspot.log 2>&1";
	if (system(cmd.c_str()) != 0)
	{
		showError(mWindow);
		return;
	}
	mWindow->pushGui(new GuiMsgBox(mWindow, _("HOTSPOT SETTINGS SAVED"), _("OK"),
		[this] { reload(); }));
}

void GuiHotspot::started()
{
	mWindow->pushGui(new GuiMsgBox(mWindow, _("HOTSPOT STARTED"), _("OK"),
		[this] { reload(); }));
}

void GuiHotspot::stopped()
{
	mWindow->pushGui(new GuiMsgBox(mWindow, _("HOTSPOT STOPPED"), _("OK"),
		[this] { reload(); }));
}

GuiHotspotClients::GuiHotspotClients(Window* window)
	: GuiSettings(window, _("CONNECTED DEVICES"))
{
	load();
}

void GuiHotspotClients::load()
{
	const std::string text = getShOutput(std::string(HOTSPOT_CMD) + " clients 2>/dev/null");
	const std::vector<std::string> lines = splitLines(text);
	int count = 0;
	for (const std::string& line : lines)
	{
		const std::vector<std::string> f = splitTabs(line);
		if (f.size() < 4)
			continue;
		const std::string& mac = f[0];
		const std::string ip = f[1];
		const std::string host = f[2];
		const std::string signal = f[3];
		const std::string label = ip + "  " + host + "  " + mac + "  " + signal + "dBm";
		addEntry(label, true, [this, mac, ip] {
			mWindow->pushGui(new GuiMsgBox(mWindow,
				std::string(_("KICK CLIENT")) + "?\n" + ip + "  " + mac,
				_("YES"), [this, mac] { kick(mac); },
				_("NO"), nullptr));
		}, "iconNetwork");
		count++;
	}

	if (count == 0)
		addEntry(_("NO CLIENTS CONNECTED"), false, nullptr);

	addEntry(_("REFRESH"), true, [this] { reload(); }, "iconRefresh");
}

void GuiHotspotClients::reload()
{
	Window* window = mWindow;
	window->pushGui(new GuiHotspotClients(window));
	close();
}

void GuiHotspotClients::kick(const std::string& mac)
{
	const std::string cmd = std::string(HOTSPOT_CMD) + " kick " + quote(mac) + " >/tmp/es_hotspot.log 2>&1";
	if (system(cmd.c_str()) != 0)
	{
		showError(mWindow);
		return;
	}
	Window* window = mWindow;
	window->pushGui(new GuiMsgBox(window, _("CLIENT KICKED"), _("OK"), [this] { reload(); }));
}
