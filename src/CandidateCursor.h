// Copyright (c) 2026 cnDenis
// SPDX-License-Identifier: MIT
#pragma once

#include "BinaryDictFormat.h"
#include <algorithm>
#include <string>
#include <utility>
#include <unordered_set>

namespace DimeBinDict
{
inline bool PassesCommonFilter(const WordRef& ref)
{
    return ref.wordLen > 1 || (ref.reserved & kWordLevelMask) != 0;
}

// One cursor per incremental query. No pointers into the mapped file survive a batch.
template<class Char>
struct CandidateCursor
{
    static_assert(sizeof(Char) == 2, "Dictionary strings are UTF-16");
    using String = std::basic_string<Char>;
    uint32_t code = 0;
    uint32_t word = 0;
    bool more = false;
    bool started = false;
    bool common = false;
    std::unordered_set<String> seen;

    // The caller uppercases the key and normalizes Wubi wildcards to '?'.
    // Return true only after finding another *visible* word, leaving it unread.
    template<class Append>
    bool Read(const CodeEntry* codes, uint32_t count, const WordRef* words,
              const uint8_t* base, const String& key, const Char* commandPrefix,
              bool onlyCommon, bool fallback, uint32_t limit, Append append)
    {
        if (key.empty()) return false;
        const auto commandLength = std::char_traits<Char>::length(commandPrefix);
        const auto wildcard = key.find(static_cast<Char>('?'));
        const auto prefix = key.substr(0, wildcard);
        auto str = [base](uint32_t offset) { return reinterpret_cast<const Char*>(base + offset); };
        auto seek = [&]() {
            auto first = std::lower_bound(codes, codes + count, prefix,
                [&](const CodeEntry& entry, const String& value) {
                    return value.compare(0, value.size(), str(entry.codeOffset), entry.codeLen) > 0;
                });
            code = static_cast<uint32_t>(first - codes);
            word = 0;
        };
        if (!started)
        {
            started = true;
            common = onlyCommon;
            seek();
        }

        uint32_t added = 0;
        for (;;)
        {
            for (; code < count; ++code, word = 0)
            {
                const auto& entry = codes[code];
                const Char* spelling = str(entry.codeOffset);
                if (entry.codeLen < prefix.size() ||
                    !std::equal(prefix.begin(), prefix.end(), spelling)) break;
                if (common && !(entry.reserved & kCodeHasCommonBit)) continue;
                if (wildcard != String::npos)
                {
                    if (key.size() != entry.codeLen ||
                        !std::equal(key.begin(), key.end(), spelling,
                            [](Char a, Char b) { return a == static_cast<Char>('?') || a == b; }))
                        continue;
                }
                for (; word < entry.wordCount; ++word)
                {
                    const auto& ref = words[entry.firstWordRef + word];
                    if (common && !PassesCommonFilter(ref)) continue;
                    String text(str(ref.wordOffset), ref.wordLen);
                    if ((wildcard != String::npos || entry.codeLen != key.size()) &&
                        text.compare(0, commandLength, commandPrefix) == 0) continue;
                    if (limit && added == limit)
                    {
                        if (!seen.count(text)) return true;
                        continue;
                    }
                    if (!seen.emplace(std::move(text)).second) continue;
                    append(entry, ref);
                    ++added;
                }
            }
            // Retry only an empty query, never an exhausted continuation.
            if (!common || !fallback || !seen.empty()) return false;
            common = false;
            seek();
        }
    }
};
}
