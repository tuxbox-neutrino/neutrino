/*
 * tarfile.cpp - a tar archive, compressed or not, read from its own headers
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 */

#include <config.h>

#include "coreapi/tarfile.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

#include <zlib.h>

namespace coreapi
{
namespace tarfile
{

namespace
{

/* The bytes of a file, or what they unpack to where gzip packed them: one part
   after the other, as files packed one by one and put together have more than
   one. Each part ends with its check sum and its length, which inflate()
   compares. Not read with gzread(): what that says of a part whose end is
   missing differs from one version of zlib to the next. */
class Source
{
	public:
		explicit Source(const std::string &path)
			: f(std::fopen(path.c_str(), "rb")), packed(false), in_part(false), damaged_(false)
		{
			std::memset(&z, 0, sizeof(z));
			z.next_in = in;
			packed = f != NULL && atPart() && inflateInit2(&z, 15 + 16) == Z_OK;
		}

		~Source()
		{
			if (packed)
				inflateEnd(&z);
			if (f != NULL)
				std::fclose(f);
		}

		bool opened() const
		{
			return f != NULL;
		}

		bool isPacked() const
		{
			return packed;
		}

		// Of a packed file: whether a part turned out to be cut short or changed,
		// or it could not be read on.
		bool damaged() const
		{
			return damaged_;
		}

		// n bytes, or as many as there are up to the end or to damage; none of a
		// file that could not be opened.
		size_t read(char *to, size_t n)
		{
			if (f == NULL)
				return 0;
			return packed ? readPacked(to, n) : readPlain(to, n);
		}

	private:
		Source(const Source &);
		Source &operator=(const Source &);

		// Whether at least n bytes of the file are at hand, read if need be.
		bool have(size_t n)
		{
			if (z.avail_in < n)
			{
				std::memmove(in, z.next_in, z.avail_in);
				z.next_in = in;
				z.avail_in += (uInt) std::fread(in + z.avail_in, 1, sizeof(in) - z.avail_in, f);
			}
			return z.avail_in >= n;
		}

		bool atPart()
		{
			return have(2) && z.next_in[0] == 0x1f && z.next_in[1] == 0x8b;
		}

		size_t readPlain(char *to, size_t n)
		{
			size_t done = 0;
			while (done < n && have(1))
			{
				const size_t some = std::min(n - done, (size_t) z.avail_in);
				std::memcpy(to + done, z.next_in, some);
				z.next_in += some;
				z.avail_in -= (uInt) some;
				done += some;
			}
			return done;
		}

		size_t readPacked(char *to, size_t n)
		{
			z.next_out = (Bytef *) to;
			z.avail_out = (uInt) n;
			while (z.avail_out > 0 && !damaged_)
			{
				if (!in_part)
				{
					// what else stands behind the last part is left out, as gzip does
					if (!atPart())
					{
						damaged_ = std::ferror(f) != 0;
						break;
					}
					inflateReset(&z);
					in_part = true;
				}
				const int got = have(1) ? inflate(&z, Z_NO_FLUSH) : Z_BUF_ERROR;
				if (got == Z_STREAM_END)
					in_part = false;
				else if (got != Z_OK)
					damaged_ = true;
			}
			return n - z.avail_out;
		}

		std::FILE *f;
		z_stream z;		// of a file that is not packed only next_in and avail_in
		Bytef in[16384];
		bool packed;
		bool in_part;		// its end was not reached yet
		bool damaged_;
};

std::string field(const char *p, size_t n)
{
	size_t len = 0;
	while (len < n && p[len] != '\0')
		++len;
	return std::string(p, len);
}

// Octal, or the base-256 form GNU tar writes a large number in.
bool number(const char *p, size_t n, unsigned long long &out)
{
	out = 0;
	if ((unsigned char) p[0] & 0x80)
	{
		if ((unsigned char) p[0] != 0x80)
			return false;
		for (size_t i = 1; i < n; ++i)
		{
			if (out >> 56)
				return false;
			out = (out << 8) | (unsigned char) p[i];
		}
		return true;
	}
	size_t i = 0;
	while (i < n && p[i] == ' ')
		++i;
	bool any = false;
	for (; i < n && p[i] >= '0' && p[i] <= '7'; ++i)
	{
		if (out >> 60)
			return false;
		out = out * 8 + (unsigned long long) (p[i] - '0');
		any = true;
	}
	for (; i < n; ++i)
		if (p[i] != ' ' && p[i] != '\0')
			return false;
	return any;
}

bool checksumOk(const char *h)
{
	unsigned long long stated;
	if (!number(h + 148, 8, stated))
		return false;
	unsigned long sum = 0;
	long ssum = 0;
	for (int i = 0; i < 512; ++i)
	{
		const char c = (i >= 148 && i < 156) ? ' ' : h[i];
		sum += (unsigned char) c;
		ssum += (signed char) c;
	}
	return stated == sum || (long long) stated == ssum;
}

bool readData(Source &f, unsigned long long size, std::string &out)
{
	if (size > 64 * 1024)
		return false;
	const size_t blocks = (size_t) ((size + 511) / 512);
	std::string buf(blocks * 512, '\0');
	if (f.read(&buf[0], buf.size()) != buf.size())
		return false;
	out.assign(buf, 0, (size_t) size);
	return true;
}

bool skipData(Source &f, unsigned long long size)
{
	unsigned long long left = ((size + 511) / 512) * 512;
	char buf[8192];
	while (left > 0)
	{
		const size_t n = left > sizeof(buf) ? sizeof(buf) : (size_t) left;
		if (f.read(buf, n) != n)
			return false;
		left -= n;
	}
	return true;
}

// The path and size records of a pax extended header.
bool paxRecords(const std::string &data, std::string &path, bool &has_path,
		unsigned long long &size, bool &has_size)
{
	size_t at = 0;
	while (at < data.size())
	{
		size_t sp = data.find(' ', at);
		if (sp == std::string::npos)
			return false;
		/* A length longer than what is left is refused while it is read, before
		   it can grow past what the arithmetic below holds: one that wrapped
		   around would point back at a record already read, for ever. */
		unsigned long long len = 0;
		for (size_t i = at; i < sp; ++i)
		{
			if (data[i] < '0' || data[i] > '9')
				return false;
			len = len * 10 + (unsigned long long) (data[i] - '0');
			if (len > data.size() - at)
				return false;
		}
		if (len < (sp - at) + 3 || data[at + len - 1] != '\n')
			return false;
		const std::string record = data.substr(sp + 1, (size_t) (at + len - 1 - (sp + 1)));
		const size_t eq = record.find('=');
		if (eq == std::string::npos)
			return false;
		const std::string key = record.substr(0, eq);
		const std::string value = record.substr(eq + 1);
		// a sparse file lays its data out differently from what the header says
		if (key.compare(0, 11, "GNU.sparse.") == 0)
			return false;
		if (key == "path")
		{
			path = value;
			has_path = true;
		}
		else if (key == "size")
		{
			const char *v = value.c_str();
			char *end = NULL;
			errno = 0;
			size = strtoull(v, &end, 10);
			if (errno != 0 || end == v || *end != '\0')
				return false;
			has_size = true;
		}
		at += (size_t) len;
	}
	return true;
}

bool writeAll(int fd, const char *buf, size_t n)
{
	size_t done = 0;
	while (done < n)
	{
		const ssize_t w = write(fd, buf + done, n - done);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return false;
		done += (size_t) w;
	}
	return true;
}

// Longer than kMaxName, or with a part between two slashes longer than kMaxPart.
bool tooLong(const std::string &name)
{
	if (name.size() > kMaxName)
		return true;
	size_t from = 0;
	for (size_t end = name.find('/'); end != std::string::npos; end = name.find('/', from))
	{
		if (end - from > kMaxPart)
			return true;
		from = end + 1;
	}
	return name.size() - from > kMaxPart;
}

} // namespace

class Reader::Impl
{
	public:
		Impl(const std::string &path, size_t max_extended)
			: f(path), has_long(false), has_pax(false), has_pax_path(false),
			  pax_size(0), has_pax_size(false), extended_(0), extended_bytes_(0),
			  max_extended_(max_extended)
		{
		}

		bool opened() const
		{
			return f.opened();
		}

		// The extended headers read so far, and the bytes in them.
		size_t extended() const
		{
			return extended_;
		}

		unsigned long long extendedBytes() const
		{
			return extended_bytes_;
		}

		bool damaged() const
		{
			return f.damaged();
		}

		// To where the check sums stand, so not at all in an archive without.
		bool readThrough(unsigned long long max)
		{
			char buf[8192];
			while (f.isPacked())
			{
				const size_t got = f.read(buf, sizeof(buf));
				if (got > max)
					return false;
				if (got < sizeof(buf))
					break;
				max -= got;
			}
			return true;
		}

		/* The next entry, its data still to be read or skipped: End at the two
		   zero blocks an archive ends with, LongName for a name of more than
		   kMaxName bytes or with a part of more than kMaxPart, whichever header
		   carries it, Broken for anything else that is not an entry this reads
		   the way tar does. */
		Got next(Member &m)
		{
			for (;;)
			{
				char h[512];
				if (f.read(h, 512) != 512)
					return Broken;
				bool zero = true;
				for (int i = 0; i < 512 && zero; ++i)
					zero = h[i] == '\0';
				if (zero)
				{
					/* The end is two zero blocks. GNU tar reads on past a lone one,
					   and unpacks what follows it, so a lone one is no end here
					   either. */
					char after[512];
					bool second = f.read(after, 512) == 512;
					for (int i = 0; i < 512 && second; ++i)
						second = after[i] == '\0';
					return second && !has_long && !has_pax ? End : Broken;
				}
				if (!checksumOk(h))
					return Broken;
				unsigned long long size;
				if (!number(h + 124, 12, size))
					return Broken;
				const std::string name = field(h, 100);
				const std::string prefixed = h[345] != '\0' ? field(h + 345, 155) + "/" + name : std::string();
				const char type = h[156] == '\0' ? '0' : h[156];

				if (type == 'L' || type == 'x')
				{
					// headers of their own count against the names an archive may hold
					if (++extended_ > max_extended_)
						return Broken;
					// two of a kind before one entry: which a tar takes is that tar's guess
					if (type == 'L' ? has_long : has_pax)
						return Broken;
					std::string data;
					if (!readData(f, size, data))
						return Broken;
					extended_bytes_ += size;
					if (type == 'L')
					{
						long_name = field(data.data(), data.size());
						has_long = true;
						if (tooLong(long_name))
							return LongName;
					}
					else
					{
						has_pax = true;
						if (!paxRecords(data, pax_path, has_pax_path, pax_size, has_pax_size))
							return Broken;
						if (has_pax_path && tooLong(pax_path))
							return LongName;
					}
					continue;
				}

				/* tar steps over the data by the pax record's size where there is
				   one, and this by the header's: told apart, the two would see
				   different entries after this one. Every size a box's settings
				   come to fits the header, so a pax size has to say the same. */
				if (has_pax_size && pax_size != size)
					return Broken;
				/* A directory has no data, and tar does not step over any for one,
				   whatever its header says: a size there would hide what follows it
				   from this read and not from tar. */
				if (type == '5' && size != 0)
					return Broken;
				unsigned long long mode;
				if (!number(h + 100, 8, mode))
					return Broken;
				// "ustar" and a NUL: a POSIX header, whose prefix field is part of the name
				const bool posix = std::memcmp(h + 257, "ustar", 6) == 0;
				const std::string path = has_pax_path ? pax_path : has_long ? long_name :
							 (posix && !prefixed.empty()) ? prefixed : name;
				/* Old tars take a file whose name ends in a slash for a directory,
				   so such a name is one only as one. The name it is unpacked as,
				   and not a header name a long name stands in for, which is cut at
				   100 bytes wherever that falls. */
				if (type != '5' && !path.empty() && path[path.size() - 1] == '/')
					return Broken;

				m = Member();
				m.names.push_back(name);
				if (!prefixed.empty())
					m.names.push_back(prefixed);
				if (has_long)
					m.names.push_back(long_name);
				if (has_pax_path)
					m.names.push_back(pax_path);
				m.path = path;
				m.type = type;
				m.size = size;
				m.mode = mode;
				has_long = has_pax = has_pax_path = has_pax_size = false;
				return Entry;
			}
		}

		// Past the data of the entry next() answered.
		bool skip(const Member &m)
		{
			return skipData(f, m.size);
		}

		// The data of the entry next() answered, written to fd, and past its padding.
		bool copy(const Member &m, int fd)
		{
			char buf[8192];
			unsigned long long left = m.size;
			while (left > 0)
			{
				const size_t n = left > sizeof(buf) ? sizeof(buf) : (size_t) left;
				if (f.read(buf, n) != n || !writeAll(fd, buf, n))
					return false;
				left -= n;
			}
			const size_t pad = (size_t) (((m.size + 511) / 512) * 512 - m.size);
			return f.read(buf, pad) == pad;
		}

	private:
		Impl(const Impl &);
		Impl &operator=(const Impl &);

		Source f;
		std::string long_name;
		bool has_long;
		bool has_pax;
		std::string pax_path;
		bool has_pax_path;
		unsigned long long pax_size;
		bool has_pax_size;
		size_t extended_;
		unsigned long long extended_bytes_;
		size_t max_extended_;
};

Reader::Reader(const std::string &path, size_t max_extended) : impl(new Impl(path, max_extended))
{
}

Reader::~Reader()
{
	delete impl;
}

bool Reader::opened() const
{
	return impl->opened();
}

Reader::Got Reader::next(Member &m)
{
	return impl->next(m);
}

bool Reader::skip(const Member &m)
{
	return impl->skip(m);
}

bool Reader::copy(const Member &m, int fd)
{
	return impl->copy(m, fd);
}

bool Reader::readThrough(unsigned long long max)
{
	return impl->readThrough(max);
}

bool Reader::damaged() const
{
	return impl->damaged();
}

size_t Reader::extended() const
{
	return impl->extended();
}

unsigned long long Reader::extendedBytes() const
{
	return impl->extendedBytes();
}

namespace
{

enum class Read { Whole, Unread, TooMany, TooMuch, LongName };

Read readAll(Reader &tar, size_t max_members, unsigned long long max_unpacked, std::vector<Member> &out)
{
	unsigned long long unpacked = 0;
	for (;;)
	{
		Member m;
		const Reader::Got got = tar.next(m);
		if (got == Reader::End)
			return !tar.readThrough(max_unpacked) ? Read::TooMuch : out.empty() ? Read::Unread : Read::Whole;
		if (got == Reader::LongName)
			return Read::LongName;
		if (got != Reader::Entry)
			return tar.extended() > max_members ? Read::TooMany : Read::Unread;
		// told by the header, before anything of the data is unpacked
		if (out.size() + 1 > max_members)
			return Read::TooMany;
		const unsigned long long before = unpacked + tar.extendedBytes();
		if (before > max_unpacked || m.size > max_unpacked - before)
			return Read::TooMuch;
		if (!tar.skip(m))
			return Read::Unread;
		out.push_back(m);
		unpacked += m.size;
	}
}

} // namespace

bool readMembers(const std::string &path, size_t max_members, unsigned long long max_unpacked,
		 const std::string &what, std::vector<Member> &out, std::string &why)
{
	Reader tar(path, max_members);
	const Read read = tar.opened() ? readAll(tar, max_members, max_unpacked, out) : Read::Unread;
	if (tar.damaged())
		why = "the archive is damaged: a part of it is missing or changed";
	else if (read == Read::TooMany)
		why = "the archive holds more names than " + what + " come to";
	else if (read == Read::TooMuch)
		why = "the archive unpacks to more than " + what + " come to";
	else if (read == Read::LongName)
		why = "the archive holds a name of more than " + std::to_string(kMaxName) +
		      " bytes or with a part of more than " + std::to_string(kMaxPart);
	else
		why = "the archive cannot be read";
	return read == Read::Whole && !tar.damaged();
}

} // namespace tarfile
} // namespace coreapi
