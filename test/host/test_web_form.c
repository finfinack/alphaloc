// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/web_form.c test/host/test_web_form.c \
//     -o /tmp/web_form_test && /tmp/web_form_test

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "web_form.h"

static int s_failures;

// Checks one field. want is NULL if the field is not valid, and unused if it is
// missing. The output buffer has exactly out_len bytes, so that the memory
// checks of run.sh notice a write behind it.
static void check(const char *body, const char *key, size_t out_len,
                  form_result_t want_result, const char *want) {
  char *out = malloc(out_len);
  if (!out) {
    exit(1);
  }
  memset(out, 'x', out_len);
  form_result_t result = form_get(body, key, out, out_len);
  bool ok = result == want_result &&
            (result == FORM_PRESENT ? strcmp(out, want) == 0 : out[0] == '\0');
  if (!ok) {
    printf("FAIL \"%s\" key %s, %u bytes: result %d\n", body, key,
           (unsigned)out_len, (int)result);
    s_failures++;
  }
  free(out);
}

// start is the password before the form is read. want is NULL if the form is
// not valid.
static void check_password(const char *body, const char *start,
                           const char *want) {
  char pass[CONFIG_STR_MAX_64];
  strcpy(pass, start);
  bool ok = form_get_password(body, "ap_pass", "ap_pass_clear", pass,
                              sizeof(pass));
  if (ok != (want != NULL) || (ok && strcmp(pass, want) != 0)) {
    printf("FAIL password case for %s\n", body);
    s_failures++;
  }
}

int main(void) {
  check("a=1&b=two+words", "a", 8, FORM_PRESENT, "1");
  check("a=1&b=two+words", "b", 16, FORM_PRESENT, "two words");
  check("a=1&b=two+words", "c", 8, FORM_MISSING, NULL);
  check("", "a", 8, FORM_MISSING, NULL);
  check("a=", "a", 8, FORM_PRESENT, "");
  check("a=1&a=2", "a", 8, FORM_PRESENT, "1"); // The first one counts.
  check("a=b=c", "a", 8, FORM_PRESENT, "b=c");

  // A value fills the buffer up to the terminating zero, and no further.
  check("a=1234567", "a", 8, FORM_PRESENT, "1234567");
  check("a=12345678", "a", 8, FORM_INVALID, NULL);
  check("a=1", "a", 2, FORM_PRESENT, "1");
  check("a=1", "a", 1, FORM_INVALID, NULL);
  check("a=", "a", 1, FORM_PRESENT, "");
  // The limit counts decoded bytes: "%C3%BC" is one letter of two bytes.
  check("a=%41%42%43", "a", 4, FORM_PRESENT, "ABC");
  check("a=%41%42%43%44", "a", 4, FORM_INVALID, NULL);
  check("a=M%C3%BCller", "a", 8, FORM_PRESENT, "M\xC3\xBCller");
  check("a=M%C3%BCllers", "a", 8, FORM_INVALID, NULL);

  // Escapes.
  check("a=%2B%26%3D%25", "a", 8, FORM_PRESENT, "+&=%");
  check("a=%4a%4A", "a", 8, FORM_PRESENT, "JJ");
  check("a=%", "a", 8, FORM_INVALID, NULL);
  check("a=%4", "a", 8, FORM_INVALID, NULL);
  check("a=x%4&b=1", "a", 8, FORM_INVALID, NULL);
  check("a=%zz", "a", 8, FORM_INVALID, NULL);
  check("a=%4g", "a", 8, FORM_INVALID, NULL);
  check("a=%00", "a", 8, FORM_INVALID, NULL); // Would cut the value short.
  check("a=x%00y", "a", 8, FORM_INVALID, NULL);
  check("a=%", "b", 8, FORM_MISSING, NULL); // Only the asked field is read.

  // A key is not found inside another key or inside a value.
  check("ap_pass_clear=1&ap_pass=secret", "ap_pass", 8, FORM_PRESENT, "secret");
  check("ap_pass_clear=1", "ap_pass", 8, FORM_MISSING, NULL);
  check("ap_pass=secret", "ap_pass_clear", 8, FORM_MISSING, NULL);
  check("x=ap_pass=1", "ap_pass", 8, FORM_MISSING, NULL);
  check("tz_rule=1&tz=2", "tz", 8, FORM_PRESENT, "2");

  // A key without '=' is not valid, but does not spoil the other fields.
  check("a", "a", 8, FORM_INVALID, NULL);
  check("a&b=1", "a", 8, FORM_INVALID, NULL);
  check("a&b=1", "b", 8, FORM_PRESENT, "1");
  check("&&b=1&", "b", 8, FORM_PRESENT, "1");
  check("=1", "a", 8, FORM_MISSING, NULL);

  // A WiFi name has up to 32 bytes.
  app_config_t cfg;
  check("wifi_ssid=12345678901234567890123456789012", "wifi_ssid",
        sizeof(cfg.wifi_ssid), FORM_PRESENT,
        "12345678901234567890123456789012");
  check("wifi_ssid=123456789012345678901234567890123", "wifi_ssid",
        sizeof(cfg.wifi_ssid), FORM_INVALID, NULL);
  check("ap_ssid=123456789012345678901234567890%C3%BC", "ap_ssid",
        sizeof(cfg.ap_ssid), FORM_PRESENT, "123456789012345678901234567890ü");
  check("ap_ssid=1234567890123456789012345678901%C3%BC", "ap_ssid",
        sizeof(cfg.ap_ssid), FORM_INVALID, NULL);

  // Passwords: an empty field keeps the saved one, the checkbox removes it.
  check_password("ap_pass=newsecret", "oldsecret", "newsecret");
  check_password("ap_pass=", "oldsecret", "oldsecret");
  check_password("other=1", "oldsecret", "oldsecret");
  check_password("ap_pass=&ap_pass_clear=1", "oldsecret", "");
  check_password("ap_pass_clear=1", "oldsecret", "");
  check_password("ap_pass=newsecret&ap_pass_clear=1", "oldsecret", NULL);
  check_password("ap_pass=%zz", "oldsecret", NULL);
  check_password("ap_pass=x&ap_pass_clear=1234", "oldsecret", NULL);
  char longest[8 + CONFIG_STR_MAX_64 + 1] = "ap_pass=";
  memset(longest + 8, 'p', CONFIG_STR_MAX_64 - 1);
  check_password(longest, "oldsecret", longest + 8);
  longest[8 + CONFIG_STR_MAX_64 - 1] = 'p'; // One more than fits.
  check_password(longest, "oldsecret", NULL);
  char small[4] = "old";
  if (form_get_password("p=long", "p", "clear", small, sizeof(small)) ||
      form_get_password("clear=1", "p", "clear", small, 0) ||
      strcmp(small, "old") != 0) {
    puts("FAIL password buffer too small");
    s_failures++;
  }

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
