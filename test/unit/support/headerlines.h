/*
 * headerlines.h - the fields of a finished HTTP header, read line by line
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 */

#ifndef __support_headerlines_h__
#define __support_headerlines_h__

#include <cstring>
#include <string>
#include <vector>

#include <strings.h>

/* The values of every field called name in a header as it goes out: the
   lines after the status line up to the empty line, each split at its first
   colon. A line ends at its line feed, with or without a carriage return
   before it, so a field put behind a bare line feed is a line of its own
   here as it is to a client that reads leniently. The name is every byte
   before the colon, compared in its whole length and without regard to
   case: a field whose name only begins or ends as name does is not counted,
   nor one that goes on behind a NUL, and one that writes name in other
   letters is. A blank after the colon is not part of the value. */
inline std::vector<std::string> fieldValues(const std::string &header, const char *name)
{
	std::vector<std::string> values;
	const size_t wanted = std::strlen(name);
	size_t at = header.find('\n');
	while (at != std::string::npos)
	{
		++at;
		const size_t end = header.find('\n', at);
		if (end == std::string::npos)
			break;
		std::string line = header.substr(at, end - at);
		if (!line.empty() && line[line.size() - 1] == '\r')
			line.erase(line.size() - 1);
		if (line.empty())
			break;
		const size_t colon = line.find(':');
		if (colon == wanted && strncasecmp(line.data(), name, wanted) == 0)
		{
			size_t from = colon + 1;
			if (from < line.size() && line[from] == ' ')
				++from;
			values.push_back(line.substr(from));
		}
		at = end;
	}
	return values;
}

#endif
