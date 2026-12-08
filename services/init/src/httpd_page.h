/* SPDX-License-Identifier: MIT */
/*
 * The page of the test HTTP server (httpd.c, "fw89 httpd start" in debug images; test/host/ui
 * serves it too for the browser walk): a small document with what the browser's text rendering
 * has to cope with, and links to follow. Rendered, it is test/emu/<board>/goldens/browser-*.png
 * and test/host/ui/goldens/<board>/browser-*.png.
 */
#pragma once

#define HTTPD_PAGE                                                                \
	"<!DOCTYPE html>\n"                                                       \
	"<html>\n"                                                                \
	"<head>\n"                                                                \
	"<meta charset=\"utf-8\">\n"                                              \
	"<title>FW89 test page</title>\n"                                         \
	"<style>body { font-family: sans-serif; }</style>\n"                      \
	"</head>\n"                                                               \
	"<body>\n"                                                                \
	"<h1>It works!</h1>\n"                                                    \
	"<p>This page comes from the phone's own <b>test server</b> on 127.0.0.1,"\
	" not from the network.</p>\n"                                            \
	"<h2>What is checked</h2>\n"                                              \
	"<ul>\n"                                                                  \
	"<li>Tags are stripped: <em>emphasis</em>, <strong>strong</strong>.</li>\n"\
	"<li>Entities: &amp; &lt; &gt; &quot; &nbsp; &#169; caf&eacute;.</li>\n"  \
	"<li>Whitespace   is\n   collapsed and paragraphs keep their breaks.</li>\n"\
	"</ul>\n"                                                                 \
	"<!-- a comment: dropped -->\n"                                           \
	"<p>See the <a href=\"/index.html\">first page</a>, the\n"                \
	"<a href=\"http://example.com/\">outside world</a> and a\n"               \
	"<a href=\"/not-found\">missing page</a>.</p>\n"                          \
	"<script>document.write(\"this never shows\");</script>\n"                \
	"<p>&copy; FW89 &middot; 2026 &mdash; <a href=\"/redirect\">once more</a></p>\n" \
	"</body>\n"                                                               \
	"</html>\n"
