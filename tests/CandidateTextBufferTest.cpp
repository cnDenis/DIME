// g++ -std=c++14 -O2 tests/CandidateTextBufferTest.cpp -o /tmp/text-buffer && /tmp/text-buffer
#include "../src/CandidateTextBuffer.h"
#include <cassert>
#include <string>

int main()
{
    CandidateTextBuffer buffer;
    wchar_t word[] = {L'工', L'业', L'X'};
    wchar_t code[] = {L'A', L'B', L'Z'};
    buffer.Append(word, 2, code, 2);
    word[0] = L'外';
    code[0] = L'Y';

    // Grow both vectors across many batches. Earlier text must remain readable.
    for (unsigned i = 1; i <= 5000; ++i)
    {
        auto value = std::to_wstring(i);
        buffer.Append(value.data(), value.size(), nullptr, 0);
    }
    assert(buffer.Count() == 5001);
    auto first = buffer.GetAt(0);
    assert(first.length == 2 && std::wstring(first.text) == L"工业");
    assert(std::wstring(first.suffix, first.suffixLength) == L"ab");
    for (unsigned i = 1; i <= 5000; ++i)
    {
        auto item = buffer.GetAt(i);
        assert(item.suffixLength == 0 && std::wstring(item.text) == std::to_wstring(i));
    }

    for (unsigned i = 0; i < 100; ++i)
    {
        buffer.Clear();
        assert(buffer.Count() == 0);
        buffer.Append(L"CMD:ENG", 7, L"临时英文", 4);
        auto command = buffer.GetAt(0);
        assert(std::wstring(command.text) == L"CMD:ENG");
        assert(std::wstring(command.suffix, command.suffixLength) == L"临时英文");
        buffer.Append(nullptr, 0, nullptr, 0);
        assert(buffer.GetAt(1).text[0] == 0);
    }
}
