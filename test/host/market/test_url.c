/* SPDX-License-Identifier: MIT */
/* apps/market/url.c on the host: which addresses it takes and how links join them. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

int main(void) {
	test_parse();
	test_join();
	if (failures) {
		fprintf(stderr, "test_url: %d failure(s)\n", failures);
		return 1;
	}
	printf("test_url: OK\n");
	return 0;
}
