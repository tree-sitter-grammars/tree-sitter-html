#include "tag.h"
#include "tree_sitter/array.h"
#include "tree_sitter/parser.h"

#include <wctype.h>

enum TokenType {
    START_TAG_NAME,
    SCRIPT_START_TAG_NAME,
    STYLE_START_TAG_NAME,
    END_TAG_NAME,
    ERRONEOUS_END_TAG_NAME,
    SELF_CLOSING_TAG_DELIMITER,
    IMPLICIT_END_TAG,
    RAW_TEXT,
    COMMENT,
};

typedef struct {
    Array(Tag) tags;
} Scanner;

static inline void advance(TSLexer *lexer) { lexer->advance(lexer, false); }

static inline void skip(TSLexer *lexer) { lexer->advance(lexer, true); }

// Tags that do not fit in the buffer are only counted.
static unsigned serialize(Scanner *scanner, char *buffer) {
    uint16_t tag_count = scanner->tags.size > UINT16_MAX ? UINT16_MAX : scanner->tags.size;
    uint16_t serialized_tag_count = 0;
    unsigned size = 2 * sizeof(uint16_t);

    for (; serialized_tag_count < tag_count; serialized_tag_count++) {
        Tag tag = scanner->tags.contents[serialized_tag_count];
        unsigned tag_size = tag.type == CUSTOM ? 1 + sizeof(tag.name_hash) : 1;
        if (size + tag_size > TREE_SITTER_SERIALIZATION_BUFFER_SIZE) {
            break;
        }
        buffer[size] = (char)tag.type;
        memcpy(&buffer[size + 1], &tag.name_hash, tag_size - 1);
        size += tag_size;
    }

    memcpy(&buffer[0], &serialized_tag_count, sizeof(uint16_t));
    memcpy(&buffer[sizeof(uint16_t)], &tag_count, sizeof(uint16_t));
    return size;
}

static void deserialize(Scanner *scanner, const char *buffer, unsigned length) {
    array_clear(&scanner->tags);
    if (length == 0) {
        return;
    }

    uint16_t serialized_tag_count, tag_count;
    memcpy(&serialized_tag_count, &buffer[0], sizeof(uint16_t));
    memcpy(&tag_count, &buffer[sizeof(uint16_t)], sizeof(uint16_t));
    unsigned size = 2 * sizeof(uint16_t);

    array_reserve(&scanner->tags, tag_count);
    for (unsigned i = 0; i < tag_count; i++) {
        Tag tag = {END_, 0};
        if (i < serialized_tag_count) {
            tag.type = (TagType)(uint8_t)buffer[size++];
            if (tag.type == CUSTOM) {
                memcpy(&tag.name_hash, &buffer[size], sizeof(tag.name_hash));
                size += sizeof(tag.name_hash);
            }
        }
        array_push(&scanner->tags, tag);
    }
}

static inline bool is_letter(int32_t c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

static inline bool is_tag_name_char(int32_t c) {
    return is_letter(c) || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == ':' || c >= 0x80;
}

// Returns a tag of type END_ if there is no tag name.
static Tag scan_tag_name(TSLexer *lexer) {
    Tag tag = {END_, 0};
    if (!is_letter(lexer->lookahead)) {
        return tag;
    }

    char name[sizeof(TAG_TYPES_BY_TAG_NAME[0].tag_name)] = {0};
    uint32_t hash = 2166136261u; // FNV-1a
    unsigned length = 0;
    for (; is_tag_name_char(lexer->lookahead); length++) {
        int32_t c = lexer->lookahead;
        if (c >= 'A' && c <= 'Z') {
            c += 'a' - 'A';
        }
        if (length < sizeof(name)) {
            name[length] = c < 0x80 ? (char)c : '?';
        }
        hash = (hash ^ (uint32_t)c) * 16777619u;
        advance(lexer);
    }

    tag.type = length < sizeof(name) ? tag_type_for_name(name) : CUSTOM;
    if (tag.type == CUSTOM) {
        tag.name_hash = hash;
    }
    return tag;
}

static bool scan_comment(TSLexer *lexer) {
    if (lexer->lookahead != '-') {
        return false;
    }
    advance(lexer);
    if (lexer->lookahead != '-') {
        return false;
    }
    advance(lexer);

    unsigned dashes = 0;
    while (lexer->lookahead) {
        switch (lexer->lookahead) {
            case '-':
                ++dashes;
                break;
            case '>':
                if (dashes >= 2) {
                    lexer->result_symbol = COMMENT;
                    advance(lexer);
                    lexer->mark_end(lexer);
                    return true;
                }
            default:
                dashes = 0;
        }
        advance(lexer);
    }
    return false;
}

static bool scan_raw_text(Scanner *scanner, TSLexer *lexer) {
    if (scanner->tags.size == 0) {
        return false;
    }

    lexer->mark_end(lexer);

    const char *end_delimiter = array_back(&scanner->tags)->type == SCRIPT ? "</SCRIPT" : "</STYLE";

    unsigned delimiter_index = 0;
    while (lexer->lookahead) {
        if (towupper(lexer->lookahead) == end_delimiter[delimiter_index]) {
            delimiter_index++;
            if (delimiter_index == strlen(end_delimiter)) {
                break;
            }
            advance(lexer);
        } else {
            delimiter_index = 0;
            advance(lexer);
            lexer->mark_end(lexer);
        }
    }

    lexer->result_symbol = RAW_TEXT;
    return true;
}

static bool scan_implicit_end_tag(Scanner *scanner, TSLexer *lexer) {
    Tag *parent = scanner->tags.size == 0 ? NULL : array_back(&scanner->tags);

    bool is_closing_tag = false;
    if (lexer->lookahead == '/') {
        is_closing_tag = true;
        advance(lexer);
    } else {
        if (parent && tag_is_void(parent)) {
            (void)array_pop(&scanner->tags);
            lexer->result_symbol = IMPLICIT_END_TAG;
            return true;
        }
    }

    Tag next_tag = scan_tag_name(lexer);
    if (next_tag.type == END_ && !lexer->eof(lexer)) {
        return false;
    }

    if (is_closing_tag) {
        // The tag correctly closes the topmost element on the stack
        if (parent && tag_eq(parent, &next_tag)) {
            return false;
        }

        // Otherwise, dig deeper and queue implicit end tags (to be nice in
        // the case of malformed HTML)
        for (unsigned i = scanner->tags.size; i > 0; i--) {
            if (tag_eq(&scanner->tags.contents[i - 1], &next_tag)) {
                (void)array_pop(&scanner->tags);
                lexer->result_symbol = IMPLICIT_END_TAG;
                return true;
            }
        }
    } else if (
        parent &&
        (
            !tag_can_contain(parent, &next_tag) ||
            ((parent->type == HTML || parent->type == HEAD || parent->type == BODY) && lexer->eof(lexer))
        )
    ) {
        (void)array_pop(&scanner->tags);
        lexer->result_symbol = IMPLICIT_END_TAG;
        return true;
    }

    return false;
}

static bool scan_start_tag_name(Scanner *scanner, TSLexer *lexer) {
    Tag tag = scan_tag_name(lexer);
    if (tag.type == END_) {
        return false;
    }
    array_push(&scanner->tags, tag);
    switch (tag.type) {
        case SCRIPT:
            lexer->result_symbol = SCRIPT_START_TAG_NAME;
            break;
        case STYLE:
            lexer->result_symbol = STYLE_START_TAG_NAME;
            break;
        default:
            lexer->result_symbol = START_TAG_NAME;
            break;
    }
    return true;
}

static bool scan_end_tag_name(Scanner *scanner, TSLexer *lexer) {
    Tag tag = scan_tag_name(lexer);
    if (tag.type == END_) {
        return false;
    }
    if (scanner->tags.size > 0 && tag_eq(array_back(&scanner->tags), &tag)) {
        (void)array_pop(&scanner->tags);
        lexer->result_symbol = END_TAG_NAME;
        return true;
    }
    lexer->result_symbol = ERRONEOUS_END_TAG_NAME;
    return true;
}

static bool scan_self_closing_tag_delimiter(Scanner *scanner, TSLexer *lexer) {
    advance(lexer);
    if (lexer->lookahead != '>' || scanner->tags.size == 0) {
        return false;
    }
    advance(lexer);
    (void)array_pop(&scanner->tags);
    lexer->result_symbol = SELF_CLOSING_TAG_DELIMITER;
    return true;
}

static bool scan(Scanner *scanner, TSLexer *lexer, const bool *valid_symbols) {
    if (valid_symbols[RAW_TEXT] && !valid_symbols[START_TAG_NAME] && !valid_symbols[END_TAG_NAME]) {
        return scan_raw_text(scanner, lexer);
    }

    while (iswspace(lexer->lookahead)) {
        skip(lexer);
    }

    switch (lexer->lookahead) {
        case '<':
            lexer->mark_end(lexer);
            advance(lexer);

            if (lexer->lookahead == '!') {
                advance(lexer);
                return scan_comment(lexer);
            }

            if (valid_symbols[IMPLICIT_END_TAG]) {
                return scan_implicit_end_tag(scanner, lexer);
            }
            break;

        case '\0':
            if (valid_symbols[IMPLICIT_END_TAG]) {
                return scan_implicit_end_tag(scanner, lexer);
            }
            break;

        case '/':
            if (valid_symbols[SELF_CLOSING_TAG_DELIMITER]) {
                return scan_self_closing_tag_delimiter(scanner, lexer);
            }
            break;

        default:
            if ((valid_symbols[START_TAG_NAME] || valid_symbols[END_TAG_NAME] ||
                 valid_symbols[ERRONEOUS_END_TAG_NAME]) &&
                !valid_symbols[RAW_TEXT]) {
                return valid_symbols[START_TAG_NAME] ? scan_start_tag_name(scanner, lexer)
                                                     : scan_end_tag_name(scanner, lexer);
            }
    }

    return false;
}

void *tree_sitter_html_external_scanner_create() {
    Scanner *scanner = (Scanner *)ts_calloc(1, sizeof(Scanner));
    return scanner;
}

bool tree_sitter_html_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid_symbols) {
    Scanner *scanner = (Scanner *)payload;
    return scan(scanner, lexer, valid_symbols);
}

unsigned tree_sitter_html_external_scanner_serialize(void *payload, char *buffer) {
    Scanner *scanner = (Scanner *)payload;
    return serialize(scanner, buffer);
}

void tree_sitter_html_external_scanner_deserialize(void *payload, const char *buffer, unsigned length) {
    Scanner *scanner = (Scanner *)payload;
    deserialize(scanner, buffer, length);
}

void tree_sitter_html_external_scanner_destroy(void *payload) {
    Scanner *scanner = (Scanner *)payload;
    array_delete(&scanner->tags);
    ts_free(scanner);
}
