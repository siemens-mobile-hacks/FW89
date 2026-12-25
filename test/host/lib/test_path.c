/* SPDX-License-Identifier: MIT */
/* lib/path: normalisation, joins, the sandbox join and the small helpers. */
#include <errno.h>

#include "check.h"
#include "path/path.h"

static void norm(const char *in, int ret, const char *out, int line) {
	char buf[128];
	snprintf(buf, sizeof(buf), "%s", in);
	int r = path_normalize(buf);
	if (r != ret || (r == 0 && strcmp(buf, out) != 0)) {
		fprintf(stderr, "line %d: normalize(\"%s\") = %d \"%s\", expected %d \"%s\"\n", line, in, r,
		        buf, ret, out);
		failures++;
	}
}

#define NORM(in, out)     norm(in, 0, out, __LINE__)
#define NORM_FAIL(in, rc) norm(in, rc, "", __LINE__)

static void test_normalize(void) {
	NORM("/", "/");
	NORM("//", "/");
	NORM("/data", "/data");
	NORM("/data/", "/data");
	NORM("//data//settings///", "/data/settings");
	NORM("/data/./settings/.", "/data/settings");
	NORM("/data/../card", "/card");
	NORM("/data/..", "/");
	NORM("/a/b/../../c/./d/..", "/c");
	NORM("/a/.../b", "/a/.../b");
	NORM("/a/..b/c", "/a/..b/c");
	NORM("/a/b..", "/a/b..");
	NORM("/.hidden/x", "/.hidden/x");
	NORM("/C:/music", "/C:/music");
	NORM_FAIL("/..", -EINVAL);
	NORM_FAIL("/data/../..", -EINVAL);
	NORM_FAIL("/../data", -EINVAL);
	NORM_FAIL("", -EINVAL);
	NORM("a", "a");
	NORM("./a/", "a");
	NORM(".", ".");
	NORM("./", ".");
	NORM("a/..", ".");
	NORM("..", "..");
	NORM("../..", "../..");
	NORM("a/../../b", "../b");
	NORM("../a/..", "..");
	NORM("../a/../..", "../..");
	NORM("a//b/./c/", "a/b/c");
	NORM("//a./..", "/");
	NORM("/data//x./../y", "/data/y");
	NORM("b//a./..", "b");
	NORM("b//a./../c", "b/c");
}

static void test_join(void) {
	char buf[32];

	CHECK_INT(path_join(buf, sizeof(buf), "/card/Music", "Album/01.mp3"), 0);
	CHECK_STR(buf, "/card/Music/Album/01.mp3");
	CHECK_INT(path_join(buf, sizeof(buf), "/card/Music/", "../Other/./x.mp3"), 0);
	CHECK_STR(buf, "/card/Other/x.mp3");
	CHECK_INT(path_join(buf, sizeof(buf), "/card/Music", "/data/media/y"), 0);
	CHECK_STR(buf, "/data/media/y");
	CHECK_INT(path_join(buf, sizeof(buf), "/card", ""), 0);
	CHECK_STR(buf, "/card");
	CHECK_INT(path_join(buf, sizeof(buf), "", "a/b"), 0);
	CHECK_STR(buf, "a/b");
	CHECK_INT(path_join(buf, sizeof(buf), "rel", "x"), 0);
	CHECK_STR(buf, "rel/x");
	CHECK_INT(path_join(buf, sizeof(buf), "/", "x"), 0);
	CHECK_STR(buf, "/x");
	CHECK_INT(path_join(buf, sizeof(buf), "/card", "../../x"), -EINVAL);
	CHECK_INT(path_join(buf, sizeof(buf), "", ""), -EINVAL);
	CHECK_INT(path_join(buf, 10, "/card", "abcd"), -ENAMETOOLONG);
	CHECK_INT(path_join(buf, 11, "/card", "abcd"), 0);
	CHECK_STR(buf, "/card/abcd");
	CHECK_INT(path_join(buf, 5, "/x", "/abcde"), -ENAMETOOLONG);
	CHECK_INT(path_join(buf, 5, "/abcde", ""), -ENAMETOOLONG);
}

static void test_join_safe(void) {
	char buf[64];
	const char *root = "/data/apps/hello";

	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "save.dat"), 0);
	CHECK_STR(buf, "/data/apps/hello/save.dat");
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "/levels/1"), 0);
	CHECK_STR(buf, "/data/apps/hello/levels/1");
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "a/../b"), 0);
	CHECK_STR(buf, "/data/apps/hello/b");
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "."), 0);
	CHECK_STR(buf, "/data/apps/hello");
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "a/./../."), 0);
	CHECK_STR(buf, "/data/apps/hello");
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, ".."), -EPERM);
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "../hello/x"), -EPERM);
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "a/../../x"), -EPERM);
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "/../../etc"), -EPERM);
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "./.."), -EPERM);
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, ""), -EINVAL);
	CHECK_INT(path_join_safe(buf, sizeof(buf), "apps", "x"), -EINVAL);
	CHECK_INT(path_join_safe(buf, sizeof(buf), "/", "x/y"), 0);
	CHECK_STR(buf, "/x/y");
	CHECK_INT(path_join_safe(buf, 20, root, "abcdefgh"), -ENAMETOOLONG);
	CHECK_INT(path_join_safe(buf, sizeof(buf), root, "..."), 0);
	CHECK_STR(buf, "/data/apps/hello/...");
	CHECK(path_is_within(buf, root));
}

static void test_helpers(void) {
	CHECK(path_is_within("/data", "/data"));
	CHECK(path_is_within("/data/settings/x", "/data"));
	CHECK(!path_is_within("/data2", "/data"));
	CHECK(!path_is_within("/dat", "/data"));
	CHECK(!path_is_within("/card", "/data"));
	CHECK(path_is_within("/card", "/"));
	CHECK(!path_is_within("card", "/"));
	CHECK(path_is_within("/data/Music/a.mp3", "/data/music"));
	CHECK(path_is_within("/card/SCREENS/x", "/card/screens"));
	CHECK(!path_is_within("/data/Musics", "/data/music"));
	CHECK(!path_is_within("/data/mus", "/data/music"));
	CHECK(!path_is_within("/DATA/music", "/data"));
	CHECK(!path_is_within("/app/Bin/x", "/app/bin"));
	/* Only ASCII letters: the file systems don't fold others. */
	CHECK(!path_is_within("/data/\xd0\x9c", "/data/\xd0\xbc"));
	CHECK(!path_is_within("/data/[", "/data/{"));
	CHECK(path_same("/data/Music/A.MP3", "/data/music/a.mp3"));
	CHECK(path_same("/data", "/data"));
	CHECK(!path_same("/data/music", "/data/music/a"));
	CHECK(!path_same("/data/music/a", "/data/music"));
	CHECK(!path_same("/app/A", "/app/a"));

	CHECK_STR(path_basename("/card/Music/01.mp3"), "01.mp3");
	CHECK_STR(path_basename("01.mp3"), "01.mp3");
	CHECK_STR(path_basename("/"), "");
	CHECK_STR(path_basename("/card/"), "");

	CHECK_INT(path_dirname_len("/card/Music/01.mp3"), 11);
	CHECK_INT(path_dirname_len("/card"), 1);
	CHECK_INT(path_dirname_len("/"), 1);
	CHECK_INT(path_dirname_len("x"), 0);
	CHECK_INT(path_dirname_len("a/b"), 1);

	CHECK_STR(path_extension("/card/Music/01.MP3"), "MP3");
	CHECK_STR(path_extension("/card/a.tar.gz"), "gz");
	CHECK_STR(path_extension("/data/.profile"), "");
	CHECK_STR(path_extension("/data/noext"), "");
	CHECK_STR(path_extension("/data.d/noext"), "");
	CHECK_STR(path_extension("/x/trailing."), "");
}

int main(void) {
	test_normalize();
	test_join();
	test_join_safe();
	test_helpers();
	return check_result("test_path");
}
