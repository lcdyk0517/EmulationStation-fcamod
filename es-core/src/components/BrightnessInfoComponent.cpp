#include "IdleDisplay.h"
#include "utils/FileSystemUtil.h"
#include <SDL_hints.h>
#include "BrightnessInfoComponent.h"
#include "ThemeData.h"
#include "PowerSaver.h"
#include "components/TextComponent.h"
#include "DisplayPanelControl.h"
#include "math/Misc.h"
#include "LocaleES.h"
#include "Window.h"

#define VISIBLE_TIME		2200
#define FADE_TIME			280
#define CHECKBRIGHTNESSDELAY	40

// Furude Rika palette: twilight violet glass, cyan to aqua progress bar
#define RIKA_TEXT			0xFFF6FF
#define RIKA_CARD			0x1B0F2F
#define RIKA_CARD_INNER		0x281845
#define RIKA_BORDER			0x5ED8F0
#define RIKA_TRACK			0x1E2B4D
#define RIKA_ACCENT			0x6EE7F9
#define RIKA_BRI_START		0x38BDF8
#define RIKA_BRI_END		0x8CF5FF
#define RIKA_KNOB			0xD9FBFF

static inline unsigned int rgba(unsigned int rgb, int alpha, int opacity)
{
	int a = alpha * opacity / 255;
	if (a < 0) a = 0;
	if (a > 255) a = 255;
	return (rgb << 8) | (unsigned int)a;
}

static void drawSakura(float cx, float cy, float r, unsigned int petal, unsigned int core, int opacity, int alpha)
{
	const float pi = 3.14159265f;
	for (int i = 0; i < 5; i++)
	{
		float a = -pi * 0.5f + i * (pi * 2.0f / 5.0f);
		float px = cx + cosf(a) * r * 0.52f;
		float py = cy + sinf(a) * r * 0.52f;
		float pr = r * 0.38f;
		Renderer::drawRoundRect(px - pr, py - pr, pr * 2, pr * 2, pr, rgba(petal, alpha, opacity));
	}
	Renderer::drawRoundRect(cx - r * 0.16f, cy - r * 0.16f, r * 0.32f, r * 0.32f, r * 0.16f, rgba(core, 255, opacity));
}

static void drawSparkle(float cx, float cy, float r, unsigned int color, int opacity, int alpha)
{
	Renderer::drawRoundRect(cx - r, cy - r * 0.18f, r * 2, r * 0.36f, r * 0.18f, rgba(color, alpha, opacity));
	Renderer::drawRoundRect(cx - r * 0.18f, cy - r, r * 0.36f, r * 2, r * 0.18f, rgba(color, alpha, opacity));
}

BrightnessInfoComponent::BrightnessInfoComponent(Window* window, bool actionLine)
	: GuiComponent(window)
{
	mDisplayTime = -1;
	mBrightness = -1;
	mCheckTime = 0;
	mFrame = nullptr;

	auto theme = ThemeData::getMenuTheme();
	auto font = theme->TextSmall.font;
	if (Renderer::isSmallScreen())
		font = theme->Text.font;

	setSize((float)Renderer::getScreenWidth(), 60.0f);

	mIcon = new TextComponent(mWindow, _U("\uF185"), font, 0x6EE7F9FF, ALIGN_CENTER);
	mIcon->setVerticalAlignment(ALIGN_CENTER);
	addChild(mIcon);

	mLabel = new TextComponent(mWindow, _("BRIGHTNESS"), font, 0xFFF6FFFF, ALIGN_LEFT);
	mLabel->setVerticalAlignment(ALIGN_CENTER);
	addChild(mLabel);

	mValue = new TextComponent(mWindow, "0%", font, 0xD9FBFFFF, ALIGN_RIGHT);
	mValue->setVerticalAlignment(ALIGN_CENTER);
	mValue->setHorizontalAlignment(ALIGN_RIGHT);
	addChild(mValue);

	setPosition(0, 0, 0);
}

BrightnessInfoComponent::~BrightnessInfoComponent()
{
	delete mIcon;
	delete mLabel;
	delete mValue;
	delete mFrame;
}

void BrightnessInfoComponent::update(int deltaTime)
{
	GuiComponent::update(deltaTime);

	if (mDisplayTime >= 0)
	{
		mDisplayTime += deltaTime;
		if (mDisplayTime > VISIBLE_TIME + FADE_TIME)
		{
			mDisplayTime = -1;
			if (isVisible())
			{
				setVisible(false);
				PowerSaver::resume();
			}
		}
	}

	mCheckTime += deltaTime;
	if (IdleDisplay::dimmed() || mCheckTime < CHECKBRIGHTNESSDELAY)
		return;
	mCheckTime = 0;

	// disp2 can run without a backlight class device. In that case
	// brightnessctl would spawn a failing shell pipeline every 40 ms.
	static const bool pollBrightness = !SDL_GetHintBoolean("DARSOS_ES_PIPELINE", SDL_FALSE) ||
		!Utils::FileSystem::getDirContent("/sys/class/backlight").empty();
	if (!pollBrightness)
		return;

	int brightness = DisplayPanelControl::getInstance()->getBrightnessLevel();
	if (brightness != mBrightness)
	{
		bool firstTime = (mBrightness < 0);
		mBrightness = brightness;

		mValue->setText(std::to_string(mBrightness) + "%");
		mIcon->setText(mBrightness <= 5 ? _U("\uF186") : _U("\uF185"));

		if (!firstTime)
		{
			mDisplayTime = 0;
			if (!isVisible())
			{
				setVisible(true);
				PowerSaver::pause();
			}
		}
	}
}

void BrightnessInfoComponent::render(const Transform4x4f& parentTrans)
{
	if (!mVisible || mDisplayTime < 0)
		return;

	int opacity = 255 - Math::max(0, (mDisplayTime - VISIBLE_TIME) * 255 / FADE_TIME);
	Transform4x4f trans = parentTrans * getTransform();
	Renderer::setMatrix(trans);

	const float screenW = (float)Renderer::getScreenWidth();
	const float cardW = Math::clamp(screenW * 0.50f, 340.0f, 560.0f);
	const float cardH = Renderer::isSmallScreen() ? 40.0f : 48.0f;
	const float cardX = (screenW - cardW) * 0.5f;
	const float cardY = Renderer::isSmallScreen() ? 8.0f : 14.0f;
	const float radius = 16.0f;

	// soft shadow + cyan border + glass card
	Renderer::drawRoundRect(cardX, cardY + 4, cardW, cardH, radius, rgba(0x000000, 105, opacity));
	Renderer::drawRoundRect(cardX - 1, cardY - 1, cardW + 2, cardH + 2, radius + 1, rgba(RIKA_BORDER, 165, opacity));
	Renderer::drawRoundRect(cardX, cardY, cardW, cardH, radius, rgba(RIKA_CARD, 242, opacity));
	Renderer::drawRoundRect(cardX + 1, cardY + 1, cardW - 2, cardH - 2, radius - 1, rgba(RIKA_CARD_INNER, 115, opacity));

	const float badge = cardH - 18.0f;
	const float badgeX = cardX + 12.0f;
	const float badgeY = cardY + (cardH - badge) * 0.5f;
	Renderer::drawRoundRect(badgeX, badgeY, badge, badge, badge * 0.5f, rgba(RIKA_ACCENT, 85, opacity));
	Renderer::drawRoundRect(badgeX + 1, badgeY + 1, badge - 2, badge - 2, (badge - 2) * 0.5f, rgba(RIKA_CARD, 240, opacity));

	mIcon->setPosition(badgeX, badgeY);
	mIcon->setSize(badge, badge);
	mIcon->setColor(rgba(RIKA_ACCENT, 255, opacity));
	const float contentX = badgeX + badge + 12.0f;
	const float rightX = cardX + cardW - 16.0f;
	const float rowH = cardH - 26.0f;
	const float rowY = cardY + 7.0f;

	mLabel->setPosition(contentX, rowY);
	mLabel->setSize(cardW * 0.5f, rowH);
	mLabel->setColor(rgba(RIKA_TEXT, 245, opacity));
	mValue->setPosition(rightX - 140.0f, rowY);
	mValue->setSize(140.0f, rowH);
	mValue->setColor(rgba(RIKA_KNOB, 255, opacity));
	const float barX = contentX;
	const float barW = rightX - contentX;
	const float barH = 8.0f;
	const float barY = cardY + cardH - 16.0f;
	const float fillW = barW * Math::clamp((float)mBrightness, 0.0f, 100.0f) / 100.0f;

	Renderer::drawRoundRect(barX, barY, barW, barH, barH * 0.5f, rgba(RIKA_TRACK, 235, opacity));
	if (fillW > 0.5f)
	{
		Renderer::drawRoundRect(barX, barY, fillW, barH, barH * 0.5f, rgba(RIKA_BRI_START, 245, opacity));
		if (fillW > 6.0f)
		{
			Renderer::drawRect(barX + 3, barY + 1, fillW - 6, barH - 2,
				rgba(RIKA_BRI_START, 255, opacity), rgba(RIKA_BRI_END, 255, opacity), true);
			Renderer::drawRect(barX + 3, barY + 1, fillW - 6, 2, rgba(0xFFFFFF, 72, opacity));
		}
	}

	const float knobR = barH * 0.5f + 2.0f;
	const float knobX = barX + Math::clamp(fillW, barH * 0.5f, barW - barH * 0.5f);
	Renderer::drawRoundRect(knobX - knobR, barY + barH * 0.5f - knobR, knobR * 2, knobR * 2, knobR, rgba(RIKA_KNOB, 255, opacity));
	Renderer::drawRoundRect(knobX - knobR * 0.42f, barY + barH * 0.5f - knobR * 0.42f,
		knobR * 0.84f, knobR * 0.84f, knobR * 0.42f, rgba(RIKA_ACCENT, 255, opacity));

	// Furude Rika motif: tiny sakura blossom with sparkles between title and value
	const float motifX = cardX + cardW * 0.58f;
	const float motifY = cardY + 17.0f;
	drawSparkle(motifX - 28, motifY + 2, 4.4f, 0xFFC4EC, opacity, 145);
	drawSakura(motifX, motifY, 7.2f, 0xFFBFEA, 0xFFF7FF, opacity, 200);
	drawSparkle(motifX + 27, motifY - 2, 3.6f, 0xFFF0FF, opacity, 130);

	mIcon->render(trans);
	mLabel->render(trans);
	mValue->render(trans);
}
