// Copyright (c) 2026 cnDenis
// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <vector>

// Window-owned copies. Offsets stay valid when appending another page grows
// the character buffer. Views are valid until the next Append or Clear.
class CandidateTextBuffer
{
    struct Entry
    {
        std::size_t offset, length, suffixLength;
    };
    std::vector<Entry> _entries;
    std::vector<wchar_t> _text;

public:
    struct View
    {
        const wchar_t* text;
        std::size_t length;
        const wchar_t* suffix;
        std::size_t suffixLength;
    };

    void Append(const wchar_t* value, std::size_t length, const wchar_t* suffix, std::size_t suffixLength)
    {
        if (!value) length = 0;
        if (!suffix) suffixLength = 0;
        const auto offset = _text.size();
        if (length) _text.insert(_text.end(), value, value + length);
        _text.push_back(0);
        for (std::size_t i = 0; i < suffixLength; ++i)
        {
            const wchar_t c = suffix[i];
            _text.push_back(c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + L'a' - L'A') : c);
        }
        _entries.push_back({offset, length, suffixLength});
    }

    View GetAt(std::size_t index) const
    {
        const Entry& e = _entries.at(index);
        const auto value = _text.data() + e.offset;
        return {value, e.length, value + e.length + 1, e.suffixLength};
    }

    unsigned Count() const { return static_cast<unsigned>(_entries.size()); }
    void Clear()
    {
        _entries.clear();
        _text.clear();
    }
};
