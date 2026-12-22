#pragma once

// The line endings of an authored file. A checkout on Windows may end lines
// with CRLF where the same file ends them with LF elsewhere (Git's
// `core.autocrlf`), and a game is the same game either way: its documents'
// one written form, its cook's keys and the fingerprint its peers compare
// are all made of these bytes. So whoever reads a file of a game's sources
// takes the CRLF out here, and nothing past it sees one. Cooked, signed and
// sent bytes are never read through this: they have the one spelling their
// writer gave them.

#include <cstddef>
#include <string>
#include <vector>

namespace rawframe::document {

/// Takes the carriage return out of every CRLF of a file that is text:
/// UTF-8 without a NUL, which no picture, sound or binary mesh is. A
/// carriage return alone stays. Any other file is left as it is.
void endLinesWithLineFeeds(std::string& file);
void endLinesWithLineFeeds(std::vector<std::byte>& file);

} // namespace rawframe::document
