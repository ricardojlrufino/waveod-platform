/* Just enough of JSON for the files waveod-desktop reads (.vfx, .nam): walking a document in memory, nothing built. */
#pragma once

#include <string.h>

static inline const char *json_space(const char *p)
{
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        p++;
    return p;
}

/* past the JSON value at p, or 0 */
static inline const char *json_skip(const char *p)
{
    int depth = 0;
    p = json_space(p);
    do {
        if (*p == '"') {
            for (p++; *p && *p != '"'; p++)
                if (*p == '\\' && p[1])
                    p++;
            if (!*p++)
                return 0;
        } else if (*p == '{' || *p == '[') {
            depth++, p++;
        } else if (*p == '}' || *p == ']') {
            depth--, p++;
        } else if (!*p) {
            return 0;
        } else if (depth) {
            p++;
        } else {
            while (*p && !strchr(",}] \n\r\t", *p))
                p++;
        }
    } while (depth > 0);
    return p;
}

/* the value of `key` in the object at p, or 0 */
static inline const char *json_member(const char *p, const char *key)
{
    size_t n = strlen(key);
    p = json_space(p);
    if (*p++ != '{')
        return 0;
    for (;;) {
        p = json_space(p);
        const char *k = p, *end = *p == '"' ? json_skip(p) : 0;
        if (!end || *(p = json_space(end)) != ':')
            return 0;
        p = json_space(p + 1);
        if ((size_t)(end - k) == n + 2 && !memcmp(k + 1, key, n))
            return p;
        if (!(p = json_skip(p)) || *(p = json_space(p)) != ',')
            return 0;
        p++;
    }
}

/* item i of the array at p, or 0 */
static inline const char *json_item(const char *p, int i)
{
    if (!p || *(p = json_space(p)) != '[')
        return 0;
    for (p = json_space(p + 1); *p && *p != ']'; p = json_space(p + 1)) {
        if (!i--)
            return p;
        if (!(p = json_skip(p)) || *(p = json_space(p)) != ',')
            return 0;
    }
    return 0;
}
