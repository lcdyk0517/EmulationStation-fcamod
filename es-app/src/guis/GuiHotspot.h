#pragma once
#ifndef ES_APP_GUIS_GUI_HOTSPOT_H
#define ES_APP_GUIS_GUI_HOTSPOT_H

#include <string>

#include "guis/GuiSettings.h"

// Hotspot management (hostapd + dnsmasq on a dedicated ap0 interface).
class GuiHotspot : public GuiSettings
{
public:
	explicit GuiHotspot(Window* window);

private:
	struct State
	{
		bool enabled = false;
		std::string iface = "ap0";
		std::string ip;
		std::string ssid;
		std::string password;
		std::string security = "wpa2";
		int clients = 0;
	};

	void load();
	void reload();
	State readState() const;
	void saveSettings(const std::string& ssid, const std::string& password, const std::string& security);
	void editSsid();
	void editPassword();
	void started();
	void stopped();

	State mState;
};

// The list of associated stations, with their DHCP/neighbour IP.
class GuiHotspotClients : public GuiSettings
{
public:
	explicit GuiHotspotClients(Window* window);

private:
	void load();
	void reload();
	void kick(const std::string& mac);
};

#endif
