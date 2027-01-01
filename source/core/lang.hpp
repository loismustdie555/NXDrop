// NXDrop: languages. The English text is the key; romfs/lang/CODE.json holds the others. Whatever is missing there shows
// up in English, so nothing can break by a missing line.
//   "{}"  takes the next value, "{1}" "{2}" take a certain one (for languages with another order)
//   "a|b" are the forms for one and for many; a language has as many forms as it needs
// The log stays English: notes are made in English and translated where they are shown, by trText().
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "core/types.hpp"
#include <functional>

namespace nxd {

struct Language { const char* code; const char* name; };        // name: as its own speakers write it
const std::vector<Language>& languages();                       // English is the first
// Which of ours fits the console's setting ("fr-CA", "zh-Hant", ...)? English if none does.
std::string languageFor(const std::string& system);

void languageFiles(std::function<std::vector<u8>(const std::string& name)> read);   // where the files come from
void consoleLanguage(const std::string& code);                 // told once, at the start
std::string consoleLanguage();
void setLanguage(const std::string& code);
std::string language();
u32 languageChanges();                                          // goes up with each change
std::string languageTable();                                    // the file as it is, for the page in the browser; "{}" for English

std::string tr(const char* english);
std::string fillIn(const std::string& pattern, const std::vector<std::string>& values);
std::string trMany(const char* english, u64 n, const std::vector<std::string>& values);

inline std::string langValue(const std::string& s) { return s; }
inline std::string langValue(const char* s) { return s; }
template <class T> requires std::is_arithmetic_v<T> std::string langValue(T n) { return std::to_string(n); }
template <class... A> std::string trf(const char* english, const A&... a) { return fillIn(tr(english), {langValue(a)...}); }
// The number is the first value.
template <class... A> std::string trn(const char* english, u64 n, const A&... a) { return trMany(english, n, {langValue(n), langValue(a)...}); }

// A finished English sentence, perhaps with values in it: finds the key it was made from. In a key, "{t}" is a value that
// is to be translated, too.
std::string trText(const std::string& english);
void textSeen(const std::string& english);                      // for the tests: NXD_SEEN=FILE collects what the program says

std::string dateText(const std::string& stamp, bool withTime);  // "20261231T181600"
std::string clockText(int hour, int minute);

}  // namespace nxd
