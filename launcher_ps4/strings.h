// The launcher's text in its languages, which are the game's 27: the choice is one for both, and
// `code` is what cgps4.ini's language= takes (scripts/game_language.py). English is the key (and
// the text in English); each other language has its table in lang/. tests/test_launcher_strings.py
// checks that every table has every text. {0}, {1}, ... are filled in by F().
#pragma once
#include <map>
#include <string>

typedef std::map<std::wstring, const wchar_t*> Strings;
#include "lang/ar.h"
#include "lang/cs.h"
#include "lang/da.h"
#include "lang/de.h"
#include "lang/el.h"
#include "lang/es.h"
#include "lang/fi.h"
#include "lang/fr.h"
#include "lang/hu.h"
#include "lang/it.h"
#include "lang/ja.h"
#include "lang/ko.h"
#include "lang/nl.h"
#include "lang/no.h"
#include "lang/pl.h"
#include "lang/pt.h"
#include "lang/pt-BR.h"
#include "lang/ro.h"
#include "lang/ru.h"
#include "lang/sv.h"
#include "lang/th.h"
#include "lang/tr.h"
#include "lang/zh-Hans.h"
#include "lang/zh-Hant.h"

struct LangInfo { const wchar_t *code, *name, *locale; const Strings* strings; };
static const LangInfo kLangs[] = {
    {L"cs", L"Čeština", L"cs-cz", &kStrings_cs},
    {L"da", L"Dansk", L"da-dk", &kStrings_da},
    {L"de", L"Deutsch", L"de-de", &kStrings_de},
    {L"en-US", L"English (US)", L"en-us", nullptr},
    {L"en-GB", L"English (UK)", L"en-gb", nullptr},
    {L"es", L"Español (España)", L"es-es", &kStrings_es},
    {L"es-419", L"Español (Latinoamérica)", L"es-mx", &kStrings_es},
    {L"fr", L"Français", L"fr-fr", &kStrings_fr},
    {L"it", L"Italiano", L"it-it", &kStrings_it},
    {L"hu", L"Magyar", L"hu-hu", &kStrings_hu},
    {L"nl", L"Nederlands", L"nl-nl", &kStrings_nl},
    {L"no", L"Norsk", L"nb-no", &kStrings_no},
    {L"pl", L"Polski", L"pl-pl", &kStrings_pl},
    {L"pt-BR", L"Português (Brasil)", L"pt-br", &kStrings_pt_BR},
    {L"pt", L"Português (Portugal)", L"pt-pt", &kStrings_pt},
    {L"ro", L"Română", L"ro-ro", &kStrings_ro},
    {L"fi", L"Suomi", L"fi-fi", &kStrings_fi},
    {L"sv", L"Svenska", L"sv-se", &kStrings_sv},
    {L"tr", L"Türkçe", L"tr-tr", &kStrings_tr},
    {L"el", L"Ελληνικά", L"el-gr", &kStrings_el},
    {L"ru", L"Русский", L"ru-ru", &kStrings_ru},
    {L"ar", L"العربية", L"ar-sa", &kStrings_ar},
    {L"th", L"ไทย", L"th-th", &kStrings_th},
    {L"ko", L"한국어", L"ko-kr", &kStrings_ko},
    {L"ja", L"日本語", L"ja-jp", &kStrings_ja},
    {L"zh-Hans", L"简体中文", L"zh-cn", &kStrings_zh_Hans},
    {L"zh-Hant", L"繁體中文", L"zh-tw", &kStrings_zh_Hant},
};
static const int LANG_COUNT = sizeof kLangs / sizeof *kLangs;

// The language with this code, or -1; also the codes the launcher saved before 0.1.1.
static int find_language(const std::wstring& code)
{
    std::wstring c = code == L"en" ? L"en-US" : code == L"zh" ? L"zh-Hans" : code;
    for (int i = 0; i < LANG_COUNT; ++i)
        if (c == kLangs[i].code) return i;
    return -1;
}

static int g_lang = find_language(L"en-US");

// Arabic: each line marked as right-to-left text (RLE ... PDF), so its words, numbers and Latin
// names come in the right order; the menu's layout stays as it is.
static std::wstring rtl(const std::wstring& s)
{
    std::wstring out = L"\u202B";
    for (wchar_t c : s) {
        if (c == L'\n') out += L"\u202C\n\u202B";
        else out += c;
    }
    return out + L"\u202C";
}

// The text in the menu's language (English when an entry is missing).
static std::wstring T(const wchar_t* english)
{
    const Strings* strings = kLangs[g_lang].strings;
    if (!strings) return english;
    auto it = strings->find(english);
    if (it == strings->end()) return english;
    return std::wstring(kLangs[g_lang].code) == L"ar" ? rtl(it->second) : it->second;
}

// {0}, {1}, ... replaced by the arguments.
template <typename... A>
static std::wstring F(std::wstring s, const A&... args)
{
    std::wstring values[] = {std::wstring(args)...};
    for (size_t i = 0; i < sizeof...(A); ++i) {
        std::wstring key = L"{" + std::to_wstring(i) + L"}";
        for (size_t p; (p = s.find(key)) != std::wstring::npos;) s.replace(p, key.size(), values[i]);
    }
    return s;
}
