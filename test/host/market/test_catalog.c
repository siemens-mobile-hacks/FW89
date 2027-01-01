/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <fw89/system/catalog.h>

#define HASH "1234567890abcdef1234567890abcdef1234567890abcdef1234567890abcdef"
#define FILE_FIELDS(ext)                                                        \
	"\"name\":\"demo\",\"version\":\"1.0\",\"size\":3027118,\"sha256\":\"" HASH \
	"\",\"url\":\"/files/" HASH ext "\""
#define BUILD "\"build\":\"sgold2-240x320\","

static void reject(const char *text, bool updates) {
	struct catalog c;
	char *buf = strdup(text);
	assert(buf);
	assert(fw89_catalog_read(&c, buf, strlen(buf), "sgold2-240x320", "EL71", updates) < 0);
	assert(!c.items && !c.count);
	free(buf);
}

int main(void) {
	struct catalog c;
	struct catalog_channels k;
	char channels[] = "{\"schema\":1,\"channels\":{\"el71\":[\"stable\",\"stable-plan\"],\"s75\":["
	                  "\"testing\"]}}";
	assert(!fw89_catalog_channels(&k, channels, strlen(channels), "EL71"));
	assert(k.mask == (CATALOG_STABLE | CATALOG_STABLE_PLAN) && !k.count && !k.builds);
	char empty[] = "{\"schema\":1,\"channels\":{\"s75\":[]}}";
	assert(!fw89_catalog_channels(&k, empty, strlen(empty), "S75") && !k.mask);
	char missing[] = "{\"schema\":1,\"channels\":{}}";
	assert(fw89_catalog_channels(&k, missing, strlen(missing), "S75") < 0);
	char named[] = "{\"schema\":1,\"channels\":{\"s75\":[\"testing\"]},\"releases\":{\"stable\":{"
	               "\"4e59af1\":\"0.2.0\",\"1234567\":7,\"abcdef1\":\"\"},\"testing\":{\"11d8305\":"
	               "\"2027-01-01-03\",\"4e59af1\":\"2026-12-30-01\"},\"later\":{\"x\":\"y\"}}}";
	assert(!fw89_catalog_channels(&k, named, strlen(named), "S75"));
	assert(k.mask == CATALOG_TESTING && k.count == 3);
	assert(!strcmp(k.builds[0].commit, "4e59af1") && !strcmp(k.builds[0].name, "0.2.0"));
	assert(!k.builds[0].testing && k.builds[1].testing && k.builds[2].testing);
	assert(!strcmp(k.builds[1].name, "2027-01-01-03"));
	free(k.builds);
	char twice[] = "{\"schema\":1,\"channels\":{\"s75\":[]},\"releases\":{\"stable\":{\"a\":\"1\","
	               "\"a\":\"2\"}}}";
	assert(fw89_catalog_channels(&k, twice, strlen(twice), "S75") < 0 && !k.builds);
	char none[] =
	        "{\"schema\":1,\"channels\":{\"s75\":[]},\"releases\":{\"stable\":{},\"testing\":[]}}";
	assert(!fw89_catalog_channels(&k, none, strlen(none), "S75") && !k.count);
	char apps[] = "{\"schema\":1,\"total\":12,\"apps\":[{" FILE_FIELDS(
	        ".pkg89") ",\"icon\":87,\"title\":\"Demo\",\"description\":\"hello\\nworld\","
	                  "\"screens\":[\"240x320\"],"
	                  "\"screenshots\":[\"/files/" HASH ".png\"]}]}";
	assert(!fw89_catalog_read(&c, apps, strlen(apps), "sgold2-240x320", "EL71", false));
	assert(c.count == 1 && c.total == 12 && c.items[0].file.size == 3027118);
	assert(c.items[0].icon == 87 && c.items[0].nshots == 1);
	assert(!strcmp(c.items[0].description, "hello\nworld"));
	free(c.items);
	char games[] = "{\"schema\":1,\"total\":2,\"apps\":[{" FILE_FIELDS(
	        ".pkg89") ",\"categories\":[\"Games\"]},{" FILE_FIELDS(".pkg89") ",\"categories\":["
	                                                                         "\"Applications\"]}]}";
	assert(!fw89_catalog_read(&c, games, strlen(games), "sgold2-240x320", "EL71", false));
	assert(c.count == 2 && c.items[0].game && !c.items[1].game);
	free(c.items);
	char updates[] = "{\"schema\":1,\"updates\":[{" BUILD "\"models\":[\"e71\"]," FILE_FIELDS(
	        ".upd89") "},{" BUILD
	                  "\"models\":[\"el71\",\"e71\"]," FILE_FIELDS(
	                          ".upd89") ",\"filename\":\"camera.upd89\",\"apps\":"
	                                    "{" FILE_FIELDS(".pkg89") "}}]}";
	assert(!fw89_catalog_read(&c, updates, strlen(updates), "sgold2-240x320", "EL71", true));
	assert(c.count == 1 && c.items[0].bundle.size == 3027118);
	assert(!strcmp(c.items[0].filename, "camera.upd89"));
	free(c.items);
	reject("{\"schema\":1,\"total\":1,\"apps\":[{\"url\":\"https://other.example/\"}]}", false);
	reject("{\"schema\":1,\"apps\":[]}", false);
	reject("{\"schema\":1,\"total\":0,\"apps\":[{" FILE_FIELDS(".pkg89") "}]}", false);
	reject("{\"schema\":1,\"total\":1,\"apps\":[{" FILE_FIELDS(".pkg89") ",\"size\":1}]}", false);
	reject("{\"schema\":1,\"updates\":[{" BUILD "\"models\":[\"el71\"]," FILE_FIELDS(
	               ".upd89") ",\"filename\":\"camera.upd89\",\"apps\":{\"name\":\"bundle\"}}]}",
	        true);
	reject("{\"schema\":1,\"updates\":[{" BUILD
	       "\"models\":[\"el71\\u0000x\"]," FILE_FIELDS(".upd89") "}]}",
	        true);
	char mismatch[] = "{\"schema\":1,\"total\":1,\"apps\":[{" FILE_FIELDS(".pkg89") "}]}";
	strstr(mismatch, "/files/")[7] = 'f';
	reject(mismatch, false);
	return 0;
}
