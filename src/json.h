#pragma once
#include "common.h"

namespace json {
struct Invalid {};
inline void require(bool ok) {
    if (!ok)
        throw Invalid{};
}
struct Json {
    enum Kind { Null, String, Boolean, Number, Object, Array } kind = Null;
    Str text;
    std::map<Str, Json> fields;
    std::vector<Json> list;
};
struct Parser {
    View input;
    bool rejectDuplicates = false;
    void digits() {
        size_t n = std::min(input.size(), input.find_first_not_of(L"0123456789"));
        require(n != 0);
        input.remove_prefix(n);
    }
    void number() {
        if (input.starts_with(L'-'))
            pop();
        if (input.starts_with(L'0'))
            pop();
        else
            digits();
        if (input.starts_with(L'.')) {
            pop();
            digits();
        }
        if (input.starts_with(L'e') || input.starts_with(L'E')) {
            pop();
            if (input.starts_with(L'+') || input.starts_with(L'-'))
                pop();
            digits();
        }
        require(input.empty());
    }
    wchar_t pop() {
        require(!input.empty());
        auto c = input.front();
        input.remove_prefix(1);
        return c;
    }
    void space() {
        auto n = input.find_first_not_of(L" \t\r\n");
        input.remove_prefix(std::min(n, input.size()));
    }
    bool eat(wchar_t c) {
        space();
        if (!input.starts_with(c))
            return false;
        pop();
        return true;
    }
    Str string() {
        require(eat(L'"'));
        Str out;
        for (;;) {
            auto c = pop();
            if (c == L'"')
                break;
            require(c >= 32);
            if (c == L'\\') {
                c = pop();
                if (c == L'u') {
                    int n = 0;
                    for (int i = 0; i < 4; i++) {
                        auto d = towupper(pop());
                        require((d >= L'0' && d <= L'9') || (d >= L'A' && d <= L'F'));
                        n = n * 16 + (d <= L'9' ? d - L'0' : d - L'A' + 10);
                    }
                    require(n != 0); // Identifiers and UI text pass through NUL-terminated Win32 APIs.
                    c = wchar_t(n);
                } else {
                    constexpr View codes = L"\"\\/bfnrt";
                    auto pos = codes.find(c);
                    require(pos != View::npos);
                    c = L"\"\\/\b\f\n\r\t"[pos];
                }
            }
            out += c;
        }
        require(out.empty() || !utf8(out).empty());
        return out;
    }
    Json value(int depth = 0) {
        require(depth < 64);
        space();
        require(!input.empty());
        Json j;
        if (eat(L'{')) {
            j.kind = Json::Object;
            if (!eat(L'}')) {
                do {
                    Str key = string();
                    require(eat(L':'));
                    require(!rejectDuplicates || !j.fields.contains(key));
                    j.fields[key] = value(depth + 1);
                } while (eat(L','));
                require(eat(L'}'));
            }
        } else if (eat(L'[')) {
            j.kind = Json::Array;
            if (!eat(L']')) {
                do {
                    j.list.push_back(value(depth + 1));
                } while (eat(L','));
                require(eat(L']'));
            }
        } else if (input.starts_with(L'"')) {
            j.kind = Json::String;
            j.text = string();
        } else {
            auto n = std::min(input.find_first_of(L",]} \r\n\t"), input.size());
            j.text = input.substr(0, n);
            input.remove_prefix(n);
            if (j.text == L"true" || j.text == L"false")
                j.kind = Json::Boolean;
            else if (j.text != L"null") {
                j.kind = Json::Number;
                Parser{j.text}.number();
            }
        }
        return j;
    }
};
} // namespace json
