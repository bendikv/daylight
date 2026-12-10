"""Address bar routing, query encoding, and DuckDuckGo Lite result links."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]

TEST = r"""
#include <assert.h>
#include <string.h>
#include "browser_search.h"

const char *tr(const char *text) { return text; }
const char *tr_n(unsigned long count, const char *one, const char *many)
{
    return count == 1 ? one : many;
}
int lang_compare(const char *a, const char *b) { return strcmp(a, b); }
bool lang_contains(const char *text, const char *part) { return strstr(text, part) != NULL; }

int main(void)
{
    char url[WEB_URL_SIZE];
    const char *results = "https://lite.duckduckgo.com/lite/?q=terms";
    assert(browser_search_address(NULL, url) == BROWSER_ADDRESS_BAD);
    assert(browser_search_address(" \t ?", url) == BROWSER_ADDRESS_BAD);
    assert(browser_search_address("m5stack", url) == BROWSER_ADDRESS_SEARCH);
    assert(!strcmp(url, "https://lite.duckduckgo.com/lite/?q=m5stack"));
    assert(browser_search_address("  cores3 documentation  ", url) == BROWSER_ADDRESS_SEARCH);
    assert(!strcmp(url, "https://lite.duckduckgo.com/lite/?q=cores3+documentation"));
    assert(browser_search_address("site:example.org cats", url) == BROWSER_ADDRESS_SEARCH);
    assert(!strcmp(url, "https://lite.duckduckgo.com/lite/?q=site%3Aexample.org+cats"));
    assert(browser_search_address("? C++ caf\xc3\xa9 & tea #1 %", url) == BROWSER_ADDRESS_SEARCH);
    assert(!strcmp(url, "https://lite.duckduckgo.com/lite/?q=C%2B%2B+caf%C3%A9+%26+tea+%231+%25"));
    assert(browser_search_address("? m5stack.com", url) == BROWSER_ADDRESS_SEARCH);
    assert(!strcmp(url, "https://lite.duckduckgo.com/lite/?q=m5stack.com"));
    assert(browser_search_address("foo\xc0\xff", url) == BROWSER_ADDRESS_BAD);
    assert(browser_search_address("foo\nbar", url) == BROWSER_ADDRESS_BAD);
    assert(browser_search_address(" Daylight.Test/path with spaces ", url) == BROWSER_ADDRESS_URL);
    assert(!strcmp(url, "https://daylight.test/path%20with%20spaces"));
    assert(browser_search_address("http://home:8080/a?q=b#part", url) == BROWSER_ADDRESS_URL);
    assert(!strcmp(url, "http://home:8080/a?q=b#part"));
    assert(browser_search_address("localhost", url) == BROWSER_ADDRESS_URL);
    assert(!strcmp(url, "https://localhost/"));
    assert(browser_search_address("router:443", url) == BROWSER_ADDRESS_URL);
    assert(!strcmp(url, "https://router:443/"));
    assert(browser_search_address("//docs.example.org", url) == BROWSER_ADDRESS_URL);
    assert(!strcmp(url, "https://docs.example.org/"));
    assert(browser_search_address("https://", url) == BROWSER_ADDRESS_BAD);
    assert(browser_search_address("http://user:secret@example.org", url) == BROWSER_ADDRESS_BAD);
    assert(browser_search_address("user:secret@example.org", url) == BROWSER_ADDRESS_BAD);
    assert(browser_search_address("javascript:alert(1)", url) == BROWSER_ADDRESS_BAD);
    assert(browser_search_address("other://example.org", url) == BROWSER_ADDRESS_BAD);
    char text[140];
    memset(text, '&', sizeof(text) - 1);
    text[sizeof(text) - 1] = 0;
    assert(browser_search_address(text, url) == BROWSER_ADDRESS_TOO_LONG);

    const char *wrapped = "//duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2Fa%3Fx%3D%2520%26z%3D%2B&rut=some-token";
    assert(browser_search_link(results, wrapped, url));
    assert(!strcmp(url, "https://example.org/a?x=%20&z=+"));
    assert(browser_search_link(results, "/l/?tracking=x&uddg=https%3A%2F%2Fexample.org", url));
    assert(!strcmp(url, "https://example.org/"));
    assert(!browser_search_link(results, "/l/?uddg=http%3A%2F%2Fexample.org", url));
    assert(!browser_search_link(results, "/l/?uddg=javascript%3Aalert%281%29", url));
    assert(!browser_search_link(results, "/l/?uddg=https%3A%2F%2Fexample.org%00", url));
    assert(!browser_search_link(results, "/l/?uddg=https%3A%2F%2Fexample.org&uddg=https%3A%2F%2Fexample.com", url));
    assert(browser_search_link("https://example.org/index", wrapped, url));
    assert(!strncmp(url, "https://duckduckgo.com/l/?", sizeof("https://duckduckgo.com/l/?") - 1));
    assert(browser_search_link(results, "https://duckduckgo.com.other.site/l/?uddg=a", url));
    assert(!strcmp(url, "https://duckduckgo.com.other.site/l/?uddg=a"));
    assert(browser_search_link(results, "https://other.site/guide", url));
    assert(!strcmp(url, "https://other.site/guide"));
    return 0;
}
"""


class BrowserSearch(unittest.TestCase):
    def test_address_bar_and_results(self):
        with tempfile.TemporaryDirectory() as directory:
            scratch = Path(directory)
            test = scratch / "test.c"
            test.write_text(TEST)
            program = scratch / "browser_search"
            sources = ("browser_search.c", "browser_net.c", "files_store.c")
            subprocess.run(
                [
                    "cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(ROOT / "main"), str(test),
                    *(str(ROOT / "main" / source) for source in sources),
                    "-o", str(program),
                ],
                check=True,
            )
            subprocess.run([str(program)], check=True)


if __name__ == "__main__":
    unittest.main()
