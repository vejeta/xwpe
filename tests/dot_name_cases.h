/* dot_name_cases.h -- the names shared by the owner and record-walk batteries.
 *
 * hidden_when_made is the design's answer for an exact wpe_own_made note, not
 * a property inferred from the owner under test.  Every other unregistered
 * name remains visible, including names that merely resemble the editor's.
 */
#ifndef TEST_DOT_NAME_CASES_H
#define TEST_DOT_NAME_CASES_H

typedef struct {
 const char *relative;
 int hidden_when_made;
} WpeDotNameCase;

static const WpeDotNameCase wpe_dot_name_cases[] = {
 { ".x", 0 },
 { "..x", 0 },
 { ".envrc", 0 },
 { ".gitattributes", 0 },
 { ".git", 0 },
 { ".GIT", 0 },
 { ".git.", 0 },
 { ".git ", 0 },
 { ".ai-hook-1-x", 1 },
 { ".xwpe-held.1", 1 },
 { ".xwpe-old.1-t.c", 1 },
 { ".xwpe-old", 0 },
 { ".xwpe-older.1-t.c", 0 },
 { ".github/workflows/.ai-hook-x.yml", 1 }
};

#define WPE_DOT_NAME_COUNT (sizeof(wpe_dot_name_cases) / sizeof(wpe_dot_name_cases[0]))

#endif
