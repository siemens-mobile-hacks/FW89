/* SPDX-License-Identifier: MIT */
/*
 * apps/browser/url.c and apps/browser/html.c on the host: what the browser's address bar
 * accepts and how a page becomes text.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "charset.h"
#include "html.h"
#include <fw89/system/url.h>

static int failures;

#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

#define CHECK_STR(got, want)                                                      \
	do {                                                                          \
		if (strcmp((got), (want))) {                                              \
			fprintf(stderr, "%s:%d: got \"%s\", want \"%s\"\n", __FILE__, __LINE__, \
			        got, want);                                                   \
			failures++;                                                           \
		}                                                                         \
	} while (0)

static void test_parse(void) {
	struct url u;
	char text[64];

	CHECK(url_parse(&u, "http://example.com/") == 0);
	CHECK_STR(u.host, "example.com");
	CHECK_STR(u.port, "");
	CHECK_STR(u.path, "/");
	CHECK(url_port(&u) == 80);
	CHECK_STR(url_text(&u, text, sizeof(text)), "http://example.com/");

	CHECK(url_parse(&u, " example.com ") == 0);
	CHECK_STR(url_text(&u, text, sizeof(text)), "http://example.com/");
	CHECK(url_parse(&u, "EXAMPLE.Com:8080/a/b?x=1#frag") == 0);
	CHECK_STR(u.host, "example.com");
	CHECK_STR(u.port, "8080");
	CHECK_STR(u.path, "/a/b?x=1");
	CHECK(url_port(&u) == 8080);
	CHECK_STR(url_text(&u, text, sizeof(text)), "http://example.com:8080/a/b?x=1");
	CHECK(url_parse(&u, "http://u:p@Host.Example/p") == 0);
	CHECK_STR(url_text(&u, text, sizeof(text)), "http://host.example/p");
	CHECK(url_parse(&u, "http://h:80/") == 0);
	CHECK_STR(u.port, "");
	CHECK(url_parse(&u, "h?q=1") == 0);
	CHECK_STR(u.path, "/?q=1");

	CHECK(url_parse(&u, "https://example.com") == 0);
	CHECK(u.https && url_port(&u) == 443);
	CHECK_STR(url_text(&u, text, sizeof(text)), "https://example.com/");
	CHECK(url_parse(&u, "HTTPS://Example.Com:443/a") == 0);
	CHECK(u.https && url_port(&u) == 443);
	CHECK_STR(u.port, "");
	CHECK_STR(url_text(&u, text, sizeof(text)), "https://example.com/a");
	CHECK(url_parse(&u, "https://h:80/") == 0);
	CHECK_STR(u.port, "80");
	CHECK_STR(url_text(&u, text, sizeof(text)), "https://h:80/");
	CHECK(url_parse(&u, "http://h:443/") == 0);
	CHECK(!u.https && url_port(&u) == 443);
	CHECK(url_parse(&u, "h:443/") == 0); /* no scheme: http, even on 443 */
	CHECK(!u.https && url_port(&u) == 443);
	CHECK(url_parse(&u, "https://u:p@Host.Example/p#f") == 0);
	CHECK_STR(url_text(&u, text, sizeof(text)), "https://host.example/p");
	CHECK(url_parse(&u, "https://") == -EINVAL);
	CHECK(url_parse(&u, "https://host:0/") == -EINVAL);
	CHECK(url_parse(&u, "https://[::1]/") == -EINVAL);

	CHECK(url_parse(&u, "http://host\r\nX:test/") == -EINVAL);
	CHECK(url_parse(&u, "http://host/a b") == -EINVAL);
	CHECK(url_parse(&u, "ftp://h/") == -EINVAL);
	CHECK(url_parse(&u, "") == -EINVAL);
	CHECK(url_parse(&u, "http://") == -EINVAL);
	CHECK(url_parse(&u, "http://host:0/") == -EINVAL);
	CHECK(url_parse(&u, "host:abc/") == -EINVAL);
	CHECK(url_parse(&u, "host:123456/") == -EINVAL);
	CHECK(url_parse(&u, "http://[::1]/") == -EINVAL);
	CHECK(url_parse(&u, "http://host:/") == -EINVAL);
	{
		char long_host[80], long_path[301], long_url[400];

		memset(long_host, 'a', sizeof(long_host));
		long_host[sizeof(long_host) - 1] = '\0';
		CHECK(url_parse(&u, long_host) == -ENAMETOOLONG);
		long_host[URL_HOST_MAX] = '\0';
		CHECK(url_parse(&u, long_host) == 0);
		memset(long_path, 'b', 300);
		long_path[300] = '\0';
		CHECK(url_parse(&u, long_path) == -ENAMETOOLONG);
		snprintf(long_url, sizeof(long_url), "http://h/%s", long_path);
		CHECK(url_parse(&u, long_url) == -ENAMETOOLONG);
		long_path[200] = '\0';
		snprintf(long_url, sizeof(long_url), "http://h/%s", long_path);
		CHECK(url_parse(&u, long_url) == 0);
	}
}

static void test_join(void) {
	struct url base, out;
	char text[64];

	CHECK(url_parse(&base, "http://h/dir/page.html") == 0);
	CHECK(url_join(&out, &base, "/a\rb") == -EINVAL);
	CHECK(url_join(&out, &base, "e.html") == 0);
	CHECK_STR(out.path, "/dir/e.html");
	CHECK_STR(out.host, "h");
	CHECK(url_join(&out, &base, "../e") == 0);
	CHECK_STR(out.path, "/e");
	CHECK(url_join(&out, &base, "/x") == 0);
	CHECK_STR(out.path, "/x");
	CHECK(url_join(&out, &base, "//other/x") == 0);
	CHECK_STR(out.host, "other");
	CHECK_STR(out.path, "/x");
	CHECK(url_join(&out, &base, "http://z:81/p") == 0);
	CHECK_STR(out.host, "z");
	CHECK_STR(out.port, "81");
	CHECK(url_join(&out, &base, "?q") == 0);
	CHECK_STR(out.path, "/dir/page.html?q");
	CHECK(url_join(&out, &base, "") == 0);
	CHECK_STR(out.path, "/dir/page.html");
	CHECK(url_join(&out, &base, "#f") == 0);
	CHECK_STR(out.path, "/dir/page.html");
	CHECK(url_join(&out, &base, "a/../b/./c") == 0);
	CHECK_STR(out.path, "/dir/b/c");
	CHECK(url_join(&out, &base, "a/b/../") == 0);
	CHECK_STR(out.path, "/dir/a/");
	CHECK(url_join(&out, &base, "..") == 0);
	CHECK_STR(out.path, "/");
	CHECK(url_join(&out, &base, "mailto:me@h") == -EINVAL);
	CHECK(url_join(&out, &base, " Tel:1") == -EINVAL);
	/* No scheme: the colon is a later part's, or no letter comes first. */
	CHECK(url_join(&out, &base, "./a:b") == 0);
	CHECK_STR(out.path, "/dir/a:b");
	CHECK(url_join(&out, &base, "?t=1:2") == 0);
	CHECK_STR(out.path, "/dir/page.html?t=1:2");
	CHECK(url_join(&out, &base, "1:2") == 0);
	CHECK_STR(out.path, "/dir/1:2");
	CHECK(url_join(&out, &base, "../../x") == 0);
	CHECK_STR(out.path, "/x");
	CHECK(url_join(&out, &base, "q?y=../z#f") == 0);
	CHECK_STR(out.path, "/dir/q?y=../z");
	CHECK(!out.https);
	/* http to https and back, as a link or a redirect; the scheme of "//host" is the base's. */
	CHECK(url_join(&out, &base, "https://h:443/p") == 0);
	CHECK(out.https && url_port(&out) == 443);
	CHECK_STR(out.port, "");
	CHECK_STR(url_text(&out, text, sizeof(text)), "https://h/p");
	CHECK(url_join(&out, &base, "HTTPS://h/p") == 0);
	CHECK(out.https);
	CHECK(url_parse(&base, "https://h/dir/page.html") == 0);
	CHECK(url_join(&out, &base, "//other/x") == 0);
	CHECK(out.https && !strcmp(out.host, "other"));
	CHECK_STR(url_text(&out, text, sizeof(text)), "https://other/x");
	CHECK(url_join(&out, &base, "http://h/p") == 0);
	CHECK(!out.https);
	CHECK(url_join(&out, &base, "/x") == 0 && out.https);
	CHECK(url_join(&out, &base, "//other:81/x") == 0 && out.https);
	CHECK_STR(url_text(&out, text, sizeof(text)), "https://other:81/x");

	/* Drop fragments even without an explicit path. Never treat a query as a directory
	   or a nested URL in it as the scheme of the reference. */
	CHECK(url_parse(&base, "http://h#intro") == 0);
	CHECK_STR(base.path, "/");
	CHECK(url_parse(&base, "h?q=1#intro") == 0);
	CHECK_STR(base.path, "/?q=1");
	CHECK(url_parse(&base, "h/d/p?img=https://other/x/y") == 0);
	CHECK_STR(base.host, "h");
	CHECK(url_parse(&base, "http://h/d/p?img=/x/y") == 0);
	CHECK(url_join(&out, &base, "next") == 0);
	CHECK_STR(out.path, "/d/next");
	CHECK(url_join(&out, &base, "?q=2#end") == 0);
	CHECK_STR(out.path, "/d/p?q=2");
	CHECK(url_join(&out, &base, "next?img=https://other/x") == 0);
	CHECK_STR(out.path, "/d/next?img=https://other/x");
	CHECK(url_join(&out, &base, "sub/") == 0);
	CHECK_STR(out.path, "/d/sub/");
	CHECK(url_join(&out, &base, "sub//pic") == 0);
	CHECK_STR(out.path, "/d/sub//pic");
	CHECK(url_join(&out, &base, "  //other/a/../b") == 0);
	CHECK_STR(out.host, "other");
	CHECK_STR(out.path, "/b");
	char ref[URL_MAX + 1];
	memset(ref, 'x', sizeof(ref) - 1);
	ref[sizeof(ref) - 1] = 0;
	CHECK(url_join(&out, &base, ref) == -ENAMETOOLONG);

	CHECK(url_parse(&base, "http://h/p?q") == 0);
	CHECK(url_join(&out, &base, "r") == 0);
	CHECK_STR(out.path, "/r");
	CHECK(url_parse(&base, "http://h") == 0);
	CHECK(url_join(&out, &base, "r") == 0);
	CHECK_STR(out.path, "/r");
}

static void test_html(void) {
	struct url base;
	struct html_links links;
	char *t;
	const char *doc = "<html><head><title>T &amp; U</title><style>x{}</style></head>"
	                   "<body><h1>Head</h1><p>Hello&nbsp;<b>world</b>!</p>"
	                   "<ul><li>One<li>Two</ul><a href=\"/x\">L</a> <a href='y.html'>M</a>"
	                   "<img src=i alt=\"Pic\"><script>var a = '<p>'</script>"
	                   "<p>a &lt; b &copy; &#233; &#x2026; &bogus; 5 &amp; 6</p></body></html>";
	const char *d2 = "  a  <br> b\r\n\tc &nbsp; <div>d</div><!-- <p>x</p> -->"
	                 "<svg><text>s</text><circle/></svg>e < f <td>g</td><td>h  ";

	CHECK(url_parse(&base, "http://h/dir/page.html") == 0);
	t = html_to_text(doc, strlen(doc), &base, &links, "Links", NULL);
	CHECK(t != NULL);
	CHECK_STR(t, "T & U\n\nHead\n\nHello\xc2\xa0world!\n\n\xE2\x80\xA2 One\n"
	             "\xE2\x80\xA2 Two\n\nL [1] M [2] [Pic]\n\na < b \xc2\xa9 \xc3\xa9 \xe2\x80\xa6"
	             " &bogus; 5 & 6\n\nLinks\n[1] http://h/x\n[2] http://h/dir/y.html");
	CHECK(links.count == 2);
	CHECK_STR(links.link[1].url, "http://h/dir/y.html");
	free(t);

	t = html_to_text(doc, strlen(doc), &base, NULL, NULL, "cut");
	CHECK(strstr(t, "[1]") == NULL);
	CHECK(strlen(t) > 10 && !strcmp(t + strlen(t) - 5, "\n\ncut"));
	free(t);

	t = html_to_text(d2, strlen(d2), &base, &links, "Links", NULL);
	CHECK_STR(t, "a\nb c \xc2\xa0\nd\ne < f g h");
	CHECK(links.count == 0);
	free(t);

	{
		const char *d = "<ul><li>a<li>b</ul>";

		t = html_to_text(d, strlen(d), &base, &links, "Links", NULL);
		CHECK_STR(t, "\xE2\x80\xA2 a\n\xE2\x80\xA2 b");
		free(t);
	}
	{
		const char *d = "&Eacute;&eacute; &#x1F642; <a href='?x=1&amp;y=2'>Go</a>";
		t = html_to_text(d, strlen(d), &base, &links, NULL, NULL);
		CHECK_STR(t, "Éé 🙂 Go [1]");
		CHECK(links.count == 1);
		CHECK_STR(links.link[0].url, "http://h/dir/page.html?x=1&y=2");
		free(t);
	}
	{
		/* The reference fits but the resolved address does not. Never offer a partial URL. */
		char d[URL_MAX + 64];
		snprintf(d, sizeof(d), "<a href='/%0247d'>Too long</a>", 1);
		t = html_to_text(d, strlen(d), &base, &links, NULL, NULL);
		CHECK_STR(t, "Too long");
		CHECK(links.count == 0);
		free(t);
	}
	{
		/* Only href is the link and only alt the text, wherever other names end like them. */
		const char *d = "<a href='/good' data-href='/bad' href='/second'>x</a>"
		                "<a data-href='/no'>y</a><img alt=Pic data-alt=No x:alt=No>";
		t = html_to_text(d, strlen(d), &base, &links, NULL, NULL);
		CHECK(links.count == 1);
		CHECK_STR(links.link[0].url, "http://h/good");
		CHECK(strstr(t, "[Pic]") && !strstr(t, "No"));
		free(t);
	}
	{
		/* Spaces around "=" are allowed; what isn't http takes no number. */
		const char *d = "<a href = \"/a\">x</a> <a href=\n'/b' >y</a> <a name href=/c>z</a>"
		                "<a href='mailto:me@h'>m</a><a href='tel:+49'>t</a>"
		                "<a href='javascript:void(0)'>j</a>";
		t = html_to_text(d, strlen(d), &base, &links, NULL, NULL);
		CHECK_STR(t, "x [1] y [2] z [3]mtj");
		CHECK(links.count == 3);
		CHECK_STR(links.link[0].url, "http://h/a");
		CHECK_STR(links.link[1].url, "http://h/b");
		CHECK_STR(links.link[2].url, "http://h/c");
		free(t);
	}
	{
		/* A link list alone, no text before it. */
		const char *d = "<a href='/l'>x</a>";

		t = html_to_text(d, strlen(d), &base, &links, "Links", NULL);
		CHECK_STR(t, "x [1]\n\nLinks\n[1] http://h/l");
		free(t);
	}
	{
		/* More links than the list holds: the rest are left unnumbered. */
		char d[2048];
		size_t n = 0;

		for (int i = 0; i < HTML_LINKS_MAX + 2; i++)
			n += (size_t)snprintf(d + n, sizeof(d) - n, "<a href=/%d>x</a> ", i);
		t = html_to_text(d, n, &base, &links, "Links", NULL);
		CHECK(links.count == HTML_LINKS_MAX);
		CHECK(strstr(t, "[32] http://h/31") != NULL);
		CHECK(strstr(t, "[33]") == NULL);
		free(t);
	}
	{
		/* Unterminated constructs at the end of the input. */
		const char *d = "<p>abc <b>bold<div class=\"x> ";

		t = html_to_text(d, strlen(d), &base, &links, "Links", NULL);
		CHECK(t != NULL);
		CHECK_STR(t, "abc bold");
		free(t);
	}
}

/* Pages in the encodings of their time, by header, by <meta> and unsaid. */
static void test_charset(void) {
	static const char want[] =
	        "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xD1\x91"; /* Привет ё */
	static const char cp1251[] = "\xCF\xF0\xE8\xE2\xE5\xF2 \xB8",
	                  koi8[] = "\xF0\xD2\xC9\xD7\xC5\xD4 \xA3";
	static const struct {
		const char *type, *head, *text, *want;
	} pages[] = {
	        {"text/html; charset=windows-1251", "", cp1251, want},
	        {"text/plain;charset=\"CP1251\"", "", cp1251, want},
	        {"text/html; charset=KOI8-R", "", koi8, want},
	        {"text/html; charset=koi8-u", "", "\xA4\xA6", "\xD1\x94\xD1\x96"},
	        {"text/html",
	                "<html><META http-equiv=\"Content-Type\" content=\"text/html; "
	                "charset=koi8-r\">",
	                koi8, want},
	        {"text/html", "<meta name=a><meta charset='windows-1251'>", cp1251, want},
	        {"text/html", "", cp1251, want},
	        {"text/html", "", want, want},
	        {"text/html; charset=utf-8", "", want, want},
	        {"text/html; charset=iso-8859-1", "", "caf\xE9 \x80", "caf\xC3\xA9 \xE2\x82\xAC"},
	        {"text/html; charset=gb2312", "", want, want}, /* it is UTF-8, whatever it says */
	        {"text/html; charset=gb2312", "", "plain", "plain"},
	        {"text/html; charset=gb2312", "", "\xC4\xE3", NULL},
	};
	for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
		char unknown[CHARSET_NAME_MAX];
		size_t head = strlen(pages[i].head), len = head + strlen(pages[i].text);
		char *body = malloc(len + 1);
		snprintf(body, len + 1, "%s%s", pages[i].head, pages[i].text);
		char *text = charset_utf8(body, &len, pages[i].type, true, unknown);
		if (!pages[i].want) {
			CHECK(!text);
			CHECK_STR(unknown, "gb2312");
			free(body);
			continue;
		}
		CHECK(text && text[len] == 0 && strlen(text) == len);
		CHECK_STR(text ? text + head : "", pages[i].want);
		free(text);
	}
	/* The <meta> of a text that isn't HTML is its text. */
	char unknown[CHARSET_NAME_MAX];
	char *body = strdup("<meta charset=koi8-r>\xCF");
	size_t len = strlen(body);
	body = charset_utf8(body, &len, "text/plain", false, unknown);
	CHECK_STR(body, "<meta charset=koi8-r>\xD0\x9F");
	free(body);
}

int main(void) {
	test_charset();
	test_parse();
	test_join();
	test_html();
	if (failures) {
		fprintf(stderr, "test_browser: %d failure(s)\n", failures);
		return 1;
	}
	printf("test_browser: OK\n");
	return 0;
}
