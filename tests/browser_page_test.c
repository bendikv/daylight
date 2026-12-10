#include "browser_page.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static browser_page_t *parse(const char *text, size_t chunk, bool plain_text)
{
    browser_page_t *page = browser_page_create();
    assert(page);
    for (size_t sent = 0, length = strlen(text); sent < length;) {
        size_t n = length - sent < chunk ? length - sent : chunk;
        assert(browser_page_feed(page, text + sent, n, plain_text));
        sent += n;
    }
    browser_page_finish(page);
    return page;
}

static void check(const browser_page_t *page, size_t index, browser_page_role_t role,
                  const char *text, const char *href)
{
    browser_page_block_t next;
    assert(browser_page_block(page, index, &next));
    assert(next.role == role);
    assert(!strcmp(next.text, text));
    assert(href ? next.href && !strcmp(next.href, href) : !next.href);
    if (role != BROWSER_PAGE_IMAGE) assert(!next.src && !next.src_fallback);
}

static void check_image(const browser_page_t *page, size_t index, const char *alt, const char *src, const char *href)
{
    browser_page_block_t next;
    check(page, index, BROWSER_PAGE_IMAGE, alt, href);
    assert(browser_page_block(page, index, &next));
    assert(next.src && !strcmp(next.src, src));
}

static void article(size_t chunk)
{
    static const char html[] =
        "<!doctype html><HEAD><!-- ignored --><title> Daylight &amp; мир </title>"
        "<meta content='>'></HEAD><body>"
        "<script>if (a < b) x = \"<p>\"; </scriptx> no </ScRiPt >"
        "<style>.test { text: \"<div>\"; }</style><h2> First &#x2014; documentation </h2>"
        "<p>Welcome <strong>back</strong>, "
        "<a data-title='a > b' href='guide?one=2&amp;next=3'>read the <i>guide</i></a>."
        " <a href=javascript:bad>Unavailable</a></p>"
        "<ul><li>One<li>Two</ul>"
        "<p>plain &bogus; &#1046; &nbsp;  text &lt;4 &#128578;.</p>"
        "<pre>K = 3\r\n\tsecond line\n\nend</pre>"
        "<form><input type=text><select><option>Control</option></select><button>Submit</button></form>"
        "</body>";
    browser_page_t *page = parse(html, chunk, false);
    assert(!strcmp(browser_page_title(page), "Daylight & мир"));
    assert(browser_page_count(page) == 8);
    assert(!browser_page_truncated(page));
    check(page, 0, BROWSER_PAGE_HEADING, "First — documentation", NULL);
    check(page, 1, BROWSER_PAGE_BODY, "Welcome back,", NULL);
    check(page, 2, BROWSER_PAGE_LINK, "read the guide", "guide?one=2&next=3");
    check(page, 3, BROWSER_PAGE_BODY, ". Unavailable", NULL);
    check(page, 4, BROWSER_PAGE_LIST, "One", NULL);
    check(page, 5, BROWSER_PAGE_LIST, "Two", NULL);
    check(page, 6, BROWSER_PAGE_BODY, "plain &bogus; Ж text <4 🙂.", NULL);
    check(page, 7, BROWSER_PAGE_PREFORMATTED, "K = 3\n    second line\n\nend", NULL);
    browser_page_free(page);
}

static void malformed(void)
{
    browser_page_t *page = parse("<p>2 < 3, broken \xcb, overlong \xe0\x80\xbf"
                                 " control &#31; and trailing &oops", 1, false);
    check(page, 0, BROWSER_PAGE_BODY, "2 < 3, broken ?, overlong ? control and trailing &oops", NULL);
    browser_page_free(page);

    page = parse("Text/plain keeps <tag> &amp;\r\n\tindented\n\xd0\xb1.", 1, true);
    check(page, 0, BROWSER_PAGE_PREFORMATTED, "Text/plain keeps <tag> &amp;\n    indented\nб.", NULL);
    browser_page_free(page);

    page = parse("<a href='file:///data'>files</a> <a href='//host/index'>link</a>"
                 "<a href=\"/my file.txt\">File with a space</a>", 4, false);
    check(page, 0, BROWSER_PAGE_BODY, "files", NULL);
    check(page, 1, BROWSER_PAGE_LINK, "link", "//host/index");
    check(page, 2, BROWSER_PAGE_LINK, "File with a space", "/my file.txt");
    browser_page_free(page);
}

static void implied_head_and_image_links(void)
{
    browser_page_t *page = parse("<html><head><title>Implicit</title><meta charset=utf-8>"
                                 "<style>.hidden { display:none; }</style>"
                                 "<p><a href='/present'>Link after the head</a></p>"
                                 "<p><a href='/'><img alt='Home &amp; help' src='logo.svg'></a></p>"
                                 "<p><a href='/named'>Visible label<img alt='Decorative icon'></a></p>", 1, false);
    assert(!strcmp(browser_page_title(page), "Implicit"));
    assert(browser_page_count(page) == 3);
    check(page, 0, BROWSER_PAGE_LINK, "Link after the head", "/present");
    check(page, 1, BROWSER_PAGE_LINK, "Home & help", "/");
    check(page, 2, BROWSER_PAGE_LINK, "Visible label", "/named");
    browser_page_free(page);

    page = parse("<head><title>Text</title>\nBody before <a href='/link'>a link</a>", 3, false);
    assert(browser_page_count(page) == 2);
    check(page, 0, BROWSER_PAGE_BODY, "Body before", NULL);
    check(page, 1, BROWSER_PAGE_LINK, "a link", "/link");
    browser_page_free(page);
}

static void images(void)
{
    static const char html[] =
        "<p>Before<img loading='lazy' id='photo' src=' ../photo.jpg?x=1&amp;y=2 ' alt='A &amp; B'>after</p>"
        "<p><a href='/full'><img src=//assets.example.com/logo.png></a></p>"
        "<a href=/fallback><img src='data:image/png;base64,abc' alt='Read it'></a>"
        "<!-- <img src='comment.jpg'> --><script> '<img src=script.jpg>' </script>"
        "<img src='#fragment'><img src='file:///secret'><img src='https://host/a&#10;bad'>"
        "<img alt='No source'>";
    browser_page_t *page = parse(html, 1, false);
    assert(browser_page_count(page) == 5 && browser_page_image_count(page) == 2);
    check(page, 0, BROWSER_PAGE_BODY, "Before", NULL);
    check_image(page, 1, "A & B", "../photo.jpg?x=1&y=2", NULL);
    check(page, 2, BROWSER_PAGE_BODY, "after", NULL);
    check_image(page, 3, "", "//assets.example.com/logo.png", "/full");
    check(page, 4, BROWSER_PAGE_LINK, "Read it", "/fallback");
    size_t block;
    assert(browser_page_anchor(page, "#photo", &block) && block == 1);
    browser_page_free(page);

    page = browser_page_create();
    assert(page);
    static const char repeated[] = "<img src='photo.jpg'>";
    for (unsigned i = 0; i < BROWSER_PAGE_IMAGE_MAX + 4; ++i)
        assert(browser_page_feed(page, repeated, sizeof(repeated) - 1, false));
    static const char text_after[] = "<p>Still readable</p>";
    assert(browser_page_feed(page, text_after, sizeof(text_after) - 1, false));
    browser_page_finish(page);
    assert(browser_page_image_count(page) == BROWSER_PAGE_IMAGE_MAX);
    assert(browser_page_count(page) == BROWSER_PAGE_IMAGE_MAX + 1);
    assert(!browser_page_truncated(page));
    check(page, BROWSER_PAGE_IMAGE_MAX, BROWSER_PAGE_BODY, "Still readable", NULL);
    browser_page_free(page);
}

static void responsive_images(size_t chunk)
{
    static const char html[] =
        "<img src='/logo.SVG?v=123' alt='' width='34' height='34'>"
        "<picture><source type='image/avif' srcset='/hero.avif'>"
        "<source type='image/webp' media='(min-width: 640px)' srcset='/desktop.webp'>"
        "<source type='image/webp' media='(max-width: 760px)' srcset='/mobile.webp'>"
        "<source type='image/webp' srcset='/fallback-source.webp'>"
        "<a href='/article'><img id='hero' src='/hero.jpg' width='1200' alt='Hero'></a></picture>"
        "<img src='/original.webp' srcset='/small.webp 160w, /big.webp 786w, "
        "/phone.webp?x=1&amp;y=2 480w, /slightly-bigger.webp 512w' alt='Screenshot'>"
        "<img src='/placeholder.png' data-src='/actual.jpg' alt='Lazy photo'>"
        "<img src='data:image/png;base64,abc' data-srcset='/2x.webp 2x, /0.5x.webp .5x, /1x.webp 1.0x' alt='Density'>"
        "<img src='/still.jpg' srcset='/nonsense.jpg 5q, /nope.avif 320w' alt='Ordinary fallback'>"
        "<img src='/pixel.png' width='1' height='1' alt=''>"
        "<img src='/map.svg' alt='Unsupported map'>"
        "<img src='/render?file=chapter' alt='Extensionless'>";
    browser_page_t *page = parse(html, chunk, false);
    browser_page_block_t block;
    size_t index;
    assert(browser_page_image_count(page) == 6 && browser_page_count(page) == 7);
    assert(browser_page_anchor(page, "#hero", &index) && index == 0);
    check_image(page, 0, "Hero", "/mobile.webp", "/article");
    assert(browser_page_block(page, 0, &block) && block.src_fallback && !strcmp(block.src_fallback, "/hero.jpg"));
    check_image(page, 1, "Screenshot", "/phone.webp?x=1&y=2", NULL);
    assert(browser_page_block(page, 1, &block) && block.src_fallback && !strcmp(block.src_fallback, "/original.webp"));
    check_image(page, 2, "Lazy photo", "/actual.jpg", NULL);
    assert(browser_page_block(page, 2, &block) && block.src_fallback && !strcmp(block.src_fallback, "/placeholder.png"));
    check_image(page, 3, "Density", "/1x.webp", NULL);
    assert(browser_page_block(page, 3, &block) && !block.src_fallback);
    check_image(page, 4, "Ordinary fallback", "/still.jpg", NULL);
    assert(browser_page_block(page, 4, &block) && !block.src_fallback);
    check(page, 5, BROWSER_PAGE_BODY, "Unsupported map", NULL);
    check_image(page, 6, "Extensionless", "/render?file=chapter", NULL);
    browser_page_free(page);
}

static void limits(void)
{
    browser_page_t *page = browser_page_create();
    assert(page);
    const char *row = "<p>small</p>";
    for (size_t i = 0; i < BROWSER_PAGE_BLOCK_MAX; ++i) assert(browser_page_feed(page, row, strlen(row), false));
    assert(!browser_page_feed(page, row, strlen(row), false));
    browser_page_finish(page);
    assert(browser_page_count(page) == BROWSER_PAGE_BLOCK_MAX);
    assert(browser_page_truncated(page));
    check(page, 0, BROWSER_PAGE_BODY, "small", NULL);
    browser_page_free(page);

    char long_line[4096];
    memset(long_line, 'x', sizeof(long_line));
    page = browser_page_create();
    assert(page);
    for (unsigned i = 0; i < 128 && !browser_page_truncated(page); ++i)
        browser_page_feed(page, long_line, sizeof(long_line), false);
    browser_page_finish(page);
    assert(browser_page_truncated(page));
    assert(browser_page_count(page) > 40 && browser_page_count(page) < BROWSER_PAGE_BLOCK_MAX);
    browser_page_block_t next;
    assert(browser_page_block(page, 0, &next) && strlen(next.text) == BROWSER_PAGE_TEXT_MAX);
    browser_page_free(page);
}

static void offline_restore(void)
{
    browser_page_t *page = browser_page_create();
    assert(page);
    browser_page_set_title(page, "Offline\nArticle");
    assert(!strcmp(browser_page_title(page), "Offline Article"));
    assert(browser_page_append(page, BROWSER_PAGE_LINK, "home", "https://example.org"));
    assert(browser_page_append(page, BROWSER_PAGE_PREFORMATTED, "1\n2", NULL));
    assert(browser_page_append_image(page, "Portrait\ncaption", "portrait.jpg", "/artist"));
    assert(!browser_page_append_image(page, "", "javascript:a", NULL));
    assert(!browser_page_append(page, BROWSER_PAGE_LINK, "no", "data:text/html,hello"));
    assert(!browser_page_append(page, BROWSER_PAGE_LINK, "no", "https://example.org/\xff"));
    assert(browser_page_count(page) == 3);
    check(page, 0, BROWSER_PAGE_LINK, "home", "https://example.org");
    check(page, 1, BROWSER_PAGE_PREFORMATTED, "1\n2", NULL);
    check_image(page, 2, "Portrait caption", "portrait.jpg", "/artist");
    browser_page_mark_truncated(page);
    assert(browser_page_truncated(page));
    browser_page_free(page);
}

static void growing_arena(void)
{
    browser_page_t *page = browser_page_create();
    assert(page);
    size_t empty_bytes = browser_page_allocated_bytes(page);
    const char article[] = "<h1>Small article</h1><p>A short description <a href='/more'>read more</a></p>";
    assert(browser_page_feed(page, article, strlen(article), false));
    browser_page_finish(page);
    size_t article_bytes = browser_page_allocated_bytes(page);
    assert(article_bytes > empty_bytes && article_bytes - empty_bytes <= 2048);
    check(page, 2, BROWSER_PAGE_LINK, "read more", "/more");
    browser_page_free(page);

    char src[411], href[411];
    memset(src, 's', sizeof(src) - 1);
    memset(href, 'h', sizeof(href) - 1);
    src[0] = href[0] = '/';
    src[sizeof(src) - 1] = href[sizeof(href) - 1] = 0;
    page = browser_page_create();
    assert(page && browser_page_append_image(page, "Gallery photo", src, href));
    size_t single_image_bytes = browser_page_allocated_bytes(page);
    for (size_t i = 1; i < 12; ++i) {
        browser_page_block_t first;
        assert(browser_page_block(page, 0, &first));
        assert(browser_page_append_image(page, first.text, first.src, first.href));
        check_image(page, i, "Gallery photo", src, href);
    }
    size_t gallery_bytes = browser_page_allocated_bytes(page);
    assert(gallery_bytes > single_image_bytes && gallery_bytes - empty_bytes < 24 * 1024);
    assert(!browser_page_truncated(page));
    check_image(page, 0, "Gallery photo", src, href);
    browser_page_free(page);
}

static void anchors(void)
{
    static const char html[] =
        "<p>Intro <a href='#%D0%9C%D0%B8%D1%80%20%26%20friends'>skip</a></p>"
        "<h1 id='Мир &amp; friends'>Destination</h1>"
        "<p id='Мир &amp; friends'>Duplicate</p>"
        "<a name=legacy></a><p>Legacy</p>"
        "<p>Inline <em id:inline='unknown' id=inline>anchor</em></p>"
        "<span id=last></span>";
    browser_page_t *page = parse(html, 1, false);
    size_t block;
    assert(browser_page_anchor(page, "#%D0%9C%D0%B8%D1%80%20%26%20friends", &block) && block == 2);
    assert(browser_page_anchor(page, "#legacy", &block) && block == 4);
    assert(browser_page_anchor(page, "#inline", &block) && block == 5);
    assert(browser_page_anchor(page, "#last", &block) && block == 5);
    assert(browser_page_anchor(page, "#top", &block) && block == 0);
    assert(browser_page_anchor(page, "#", &block) && block == 0);
    assert(!browser_page_anchor(page, "#Legacy", &block));
    assert(!browser_page_anchor(page, "#legacy%00", &block));
    assert(!browser_page_anchor(page, "#unknown", &block));
    assert(browser_page_anchor_count(page) == 4);

    browser_page_t *restored = browser_page_create();
    assert(restored);
    for (size_t i = 0; i < browser_page_count(page); ++i) {
        browser_page_block_t row;
        assert(browser_page_block(page, i, &row));
        assert(browser_page_append(restored, row.role, row.text, row.href));
    }
    for (size_t i = 0; i < browser_page_anchor_count(page); ++i) {
        const char *name;
        assert(browser_page_anchor_at(page, i, &name, &block));
        assert(browser_page_add_anchor(restored, name, block));
    }
    assert(!browser_page_add_anchor(restored, "outside", browser_page_count(restored)));
    assert(browser_page_anchor(restored, "Мир & friends", &block) && block == 2);
    browser_page_free(restored);
    browser_page_free(page);

    page = browser_page_create();
    assert(page);
    for (unsigned i = 0; i <= BROWSER_PAGE_ANCHOR_MAX; ++i) {
        char line[64];
        int n = snprintf(line, sizeof(line), "<p id=section-%u>Text</p>", i);
        assert(n > 0 && (size_t)n < sizeof(line));
        assert(browser_page_feed(page, line, (size_t)n, false));
    }
    browser_page_finish(page);
    assert(browser_page_count(page) == BROWSER_PAGE_ANCHOR_MAX + 1);
    assert(browser_page_anchor_count(page) == BROWSER_PAGE_ANCHOR_MAX);
    assert(!browser_page_truncated(page));
    browser_page_free(page);
}

int main(void)
{
    for (size_t n = 1; n <= 29; ++n) article(n);
    malformed();
    implied_head_and_image_links();
    images();
    for (size_t n = 1; n <= 7; ++n) responsive_images(n);
    limits();
    offline_restore();
    growing_arena();
    anchors();
    puts("Streaming HTML, plain text, links, images, anchors, UTF-8, document limits and offline restoration passed.");
}
