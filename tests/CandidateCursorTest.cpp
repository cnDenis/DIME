// Run from the repository root:
// g++ -std=c++14 -O2 tests/CandidateCursorTest.cpp -o /tmp/cursor && /tmp/cursor
#include "../src/CandidateCursor.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <vector>

using namespace DimeBinDict;
using Text = std::u16string;
using Results = std::vector<std::pair<Text, Text>>;

struct Dictionary
{
    std::vector<uint8_t> bytes;
    const Header* header;
    const CodeEntry* codes;
    const WordRef* words;

    explicit Dictionary(const char* path)
    {
        std::ifstream input(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        header = reinterpret_cast<const Header*>(bytes.data());
        assert(ValidateHeader(header, bytes.size()));
        assert(ValidatePoolContents(header, bytes.data(), bytes.size()));
        codes = reinterpret_cast<const CodeEntry*>(bytes.data() + header->codeEntryOffset);
        words = reinterpret_cast<const WordRef*>(bytes.data() + header->wordRefOffset);
    }

    Text text(uint32_t offset, uint16_t length) const
    {
        return Text(reinterpret_cast<const char16_t*>(bytes.data() + offset), length);
    }

    // Independent full scan, with no seek, per-code filter or pagination.
    Results reference(const Text& key, bool common, bool fallback) const
    {
        Results result;
        std::set<Text> seen;
        for (uint32_t i = 0; i < header->codeCount; ++i)
        {
            const auto& entry = codes[i];
            Text code = text(entry.codeOffset, entry.codeLen);
            bool wildcard = key.find(u'?') != Text::npos;
            if (code.size() < key.size() || (wildcard && code.size() != key.size())) continue;
            bool match = true;
            for (size_t j = 0; j < key.size(); ++j)
                if (key[j] != u'?' && key[j] != code[j]) match = false;
            if (!match) continue;
            for (uint32_t j = 0; j < entry.wordCount; ++j)
            {
                const auto& ref = words[entry.firstWordRef + j];
                if (common && ref.wordLen == 1 && !(ref.reserved & kWordLevelMask)) continue;
                Text value = text(ref.wordOffset, ref.wordLen);
                if (code != key && value.substr(0, 4) == u"CMD:") continue;
                if (seen.insert(value).second) result.emplace_back(code, value);
            }
        }
        if (result.empty() && common && fallback) return reference(key, false, false);
        return result;
    }

    Results check(const Text& key, bool common, bool fallback = true) const
    {
        const auto expected = reference(key, common, fallback);
        for (uint32_t limit : {1u, 5u, 25u, 50u, 0u})
        {
            CandidateCursor<char16_t> cursor;
            Results result;
            bool more;
            do
            {
                size_t before = result.size();
                more = cursor.Read(codes, header->codeCount, words, bytes.data(), key, u"CMD:",
                    common, fallback, limit, [&](const CodeEntry& code, const WordRef& word) {
                        result.emplace_back(text(code.codeOffset, code.codeLen), text(word.wordOffset, word.wordLen));
                    });
                assert(!more || (limit && result.size() == before + limit));
                assert(more == (result.size() < expected.size()));
            } while (more);
            assert(result == expected);
        }
        return expected;
    }
};

int main()
{
    Dictionary wubi("Dictionary/wubi98.bin");
    auto dat = wubi.check(u"DAT", true);
    assert(dat.size() == 7 && dat[4].second == u"左迁" && dat.back().second == u"左移");
    auto a = wubi.check(u"A", true);
    assert(a.front().first == u"A" && a.front().second == u"工" && a[6].second == u"藏匿");
    assert(wubi.check(u"DATE", true).front().second == u"CMD:DATE");
    assert(wubi.check(u"AAAB", true, false).empty());
    assert(!wubi.check(u"AAAB", true).empty());
    Dictionary other("Dictionary/wubi86.bin");
    Dictionary pinyin("Dictionary/pinyin.bin");
    for (bool common : {false, true})
    {
        for (auto key : {u"A", u"AA", u"DAT", u"DA?E", u"A???", u"D?T", u"ZZZZZZ"})
        {
            wubi.check(key, common);
            other.check(key, common);
        }
        for (auto key : {u"Z", u"SHI", u"YI"}) pinyin.check(key, common);
    }
    std::cout << "Candidate cursor checks passed. Unique common A candidates: " << a.size() << '\n';
}
