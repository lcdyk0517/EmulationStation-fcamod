#pragma once

#include <mutex>
#include "GuiComponent.h"

class ComponentGrid;
class NinePatchComponent;
class TextComponent;
class Window;

class VolumeInfoComponent : public GuiComponent
{
public:
	VolumeInfoComponent(Window* window, bool actionLine = true);
	~VolumeInfoComponent();

	void render(const Transform4x4f& parentTrans) override;
	void update(int deltaTime) override;

	void reset() { mVolume = -1; }

private:
	NinePatchComponent* mFrame;
	TextComponent*		mIcon;
	TextComponent*		mLabel;
	TextComponent*		mValue;

	int mVolume;

	int mCheckTime;
	int mDisplayTime;
};