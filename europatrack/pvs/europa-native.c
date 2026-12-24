#include <Au/import>

static Au_t game_type(void *base) {
    return (Au_t)((struct _Au *)base + 1);
}

int game_offset(void *base, const char *field) {
    Au_t member = find_member(game_type(base), (symbol)field, AU_MEMBER_VAR, 0, false);
    return member ? member->offset : -1;
}

void *game_new(void *base) {
    return alloc_new(game_type(base), 0, NULL, NULL, NULL, __FILE__, __LINE__, 0);
}

void *game_string(const char *text) {
    return string(text);
}
