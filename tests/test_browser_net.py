"""Portable coverage for browser navigation and the simulator response stream."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

TEST = r"""
#include <assert.h>
#include <string.h>
#include "browser_net.h"

const char *tr(const char *s) { return s; }

typedef struct {
    char url[WEB_URL_SIZE], first[400];
    unsigned chunks;
    bool html, abort_after_begin;
} document_t;

static bool begin(void *ctx, const char *url, bool html)
{
    document_t *doc = ctx;
    assert(!doc->url[0]);
    strcpy(doc->url, url);
    doc->html = html;
    return true;
}
static bool chunk(void *ctx, const char *body, size_t size)
{
    document_t *doc = ctx;
    if (doc->abort_after_begin) return false;
    assert(doc->url[0] && size && size < sizeof(doc->first));
    if (!doc->chunks++) memcpy(doc->first, body, size);
    return true;
}
static bool cancelled(void *ctx)
{
    (void)ctx;
    return false;
}

int main(void)
{
    char out[WEB_URL_SIZE];
    assert(web_url_enter("  Daylight.Test  ", out) && !strcmp(out, "https://daylight.test/"));
    assert(web_url_enter("http://127.0.0.1:8080", out) && !strcmp(out, "http://127.0.0.1:8080/"));
    assert(web_url_enter("https://[2001:DB8::1]:443?q=x", out) && !strcmp(out, "https://[2001:db8::1]:443/?q=x"));
    assert(web_url_enter("HTTPS://EXAMPLE.COM/some path/\xc3\xa9?q=%2f#top", out) &&
           !strcmp(out, "https://example.com/some%20path/%C3%A9?q=%2F#top"));
    assert(web_url_valid(out));
    assert(!web_url_valid("example.com/"));
    assert(!web_url_enter("http://user@example.com/", out));
    assert(!web_url_enter("http://server:65536/", out));
    assert(!web_url_enter("http://-example.com/", out));
    assert(!web_url_enter("file:///example", out));
    assert(!web_url_enter("http://example.com/%2", out));
    assert(!web_url_enter("http://example.com/a\rb", out));
    assert(!web_url_enter("http://example.com\\evil", out));
    char oversized[WEB_URL_SIZE+1];
    memset(oversized, 'a', sizeof(oversized)-1);
    oversized[sizeof(oversized)-1] = 0;
    assert(!web_url_enter(oversized, out));

    const char *base = "https://example.com/site/intro.html?old=1#before";
    assert(web_url_resolve(base, "../guide/./one", out) &&
           !strcmp(out, "https://example.com/guide/one"));
    assert(web_url_resolve(base, "?new=1", out) &&
           !strcmp(out, "https://example.com/site/intro.html?new=1"));
    assert(web_url_resolve(base, "#heading", out) &&
           !strcmp(out, "https://example.com/site/intro.html?old=1#heading"));
    assert(web_url_resolve(base, "/a//b/../", out) &&
           !strcmp(out, "https://example.com/a//"));
    assert(web_url_resolve(base, "//second.example/new", out) &&
           !strcmp(out, "https://second.example/new"));
    assert(web_url_resolve("https://example.com", "one", out) &&
           !strcmp(out, "https://example.com/one"));
    assert(!web_url_resolve(base, "mailto:hello@example.com", out));
    assert(!web_url_resolve(base, "javascript:void(0)", out));
    assert(!web_url_resolve(base, "https://", out));

    char error[160];
    document_t doc = {0};
    web_tls_result_t tls = WEB_TLS_VERIFIED;
    const web_sink_t sink = {&doc, begin, chunk, cancelled, &tls};
    assert(web_fetch("https://daylight.test/", &sink, error, sizeof(error)));
    assert(tls == WEB_TLS_NONE); /* Desktop fixtures never perform TLS. */
    assert(doc.html && doc.chunks > 10 && strstr(doc.first, "Open a second page"));
    memset(&doc, 0, sizeof(doc));
    assert(web_fetch("https://daylight.test/redirect", &sink, error, sizeof(error)));
    assert(doc.html && doc.chunks == 1 && !strcmp(doc.url, "https://daylight.test/next"));
    memset(&doc, 0, sizeof(doc));
    assert(web_fetch("https://daylight.test/plain#title", &sink, error, sizeof(error)));
    assert(!doc.html && doc.chunks == 1 && strstr(doc.first, "Plain text"));
    memset(&doc, 0, sizeof(doc));
    doc.abort_after_begin = true;
    assert(!web_fetch("https://daylight.test/", &sink, error, sizeof(error)));
    assert(doc.chunks == 0 && error[0]);
    return 0;
}
"""


class BrowserNetwork(unittest.TestCase):
    def test_urls_and_stream_callbacks(self):
        with tempfile.TemporaryDirectory() as tmp:
            stage = Path(tmp)
            test = stage / "test.c"
            test.write_text(TEST)
            executable = stage / "browser_net_test"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "main"),
                 str(test), str(ROOT / "main/browser_net.c"), "-o", str(executable)],
                check=True,
            )
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
