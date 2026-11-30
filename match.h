#pragma once

namespace search {
inline unsigned long long letters(const wchar_t* text)
{
    unsigned long long mask = 0;
    for (; *text; ++text) mask |= 1ull << (*text & 63);
    return mask;
}

inline int where(const wchar_t* text, const wchar_t* query)
{
    if (!*query) return 0;
    for (int offset = 0; text[offset]; ++offset) {
        unsigned k = 0;
        while (query[k] && text[offset + k] == query[k]) ++k;
        if (!query[k]) return offset;
    }
    return -1;
}

inline unsigned rank(const wchar_t* name, const wchar_t* model, const wchar_t* category,
                     unsigned long long fields, const wchar_t* query, unsigned long long requested)
{
    if ((fields & requested) != requested) return 4;
    const int at = where(name, query);
    if (at == 0) {
        unsigned length = 0;
        while (query[length]) ++length;
        return name[length] ? 1 : 0;
    }
    if (at > 0) return 2;
    return where(model, query) >= 0 || where(category, query) >= 0 ? 3 : 4;
}
}
