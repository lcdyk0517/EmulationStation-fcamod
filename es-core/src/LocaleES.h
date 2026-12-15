#pragma once
#ifndef _LOCALE_H_
#define _LOCALE_H_

#include <string>
#include <map>
#include <functional>
#include "utils/StringUtil.h"

#if defined(WIN32)
#define _U(x) Utils::String::convertFromWideString(L ## x)
#else
#define _U(x) x
#endif

struct PluralRule
{
	std::string key;
	std::string rule;
	std::function<int(int n)> evaluate;
};

class EsLocale
{
public:
	static std::string init(std::string locale, std::string path);
	static std::string changeLocale(const std::string& locale);

	static const std::string getText(const std::string& text);
	static const std::string getTextWithContext(const std::string& context, const std::string& text);
	static const std::string nGetText(const std::string msgid, const std::string msgid_plural, int n);

	static const std::string getLanguage() { return mCurrentLanguage; }

	static const bool isRTL();

	static const void reset() { mCurrentLanguageLoaded = false; }

private:
	static void checkLocalisationLoaded();
	static std::map<std::string, std::string> mItems;
	static std::string mCurrentLanguage;
	static bool mCurrentLanguageLoaded;

	static PluralRule mPluralRule;
};

#define _(x) EsLocale::getText(x)

inline const char* es_ngettext(const char* msgid, const char* msgid_plural, int n)
{
	thread_local std::string result;
	result = EsLocale::nGetText(msgid, msgid_plural, n);
	return result.c_str();
}

#endif
