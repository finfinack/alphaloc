#ifndef ALPHALOC_WEB_FORM_H
#define ALPHALOC_WEB_FORM_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
  FORM_MISSING,
  FORM_PRESENT,
  FORM_INVALID,
} form_result_t;

// Decode the first matching field of a null-terminated URL-encoded form.
// Reject malformed escapes, embedded nulls, missing '=' and values that
// do not fit in out_len bytes including the terminator.
form_result_t form_get(const char *body, const char *key, char *out,
                       size_t out_len);

// Reads a password field and its "no password" checkbox. The page never shows
// saved passwords, so an empty field keeps the current one. Returns false if
// the form is not valid.
bool form_get_password(const char *body, const char *key,
                       const char *clear_key, char *pass, size_t pass_len);

#endif
