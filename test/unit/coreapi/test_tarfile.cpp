/*
 * test_tarfile.cpp - what the reader of uploaded archives takes and refuses
 *
 * Copyright (C) 2026 Tuxbox-Project
 *
 * License: GPL-2.0-or-later
 *
 * The archives are built block by block, so that a case can hold what no tar
 * writes, and compressed here, so that a case can cut or change the result.
 */

#include "support/catch.hpp"

#include "coreapi/tarfile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <zlib.h>

using coreapi::tarfile::Member;
using coreapi::tarfile::Reader;
using coreapi::tarfile::kMaxName;
using coreapi::tarfile::kMaxPart;
using coreapi::tarfile::readMembers;

namespace
{

// A file of the case's own, gone with it.
class ArchiveFile
{
	public:
		explicit ArchiveFile(const std::string &bytes)
		{
			char name[] = "/tmp/test_tarfile_XXXXXX";
			const int fd = mkstemp(name);
			REQUIRE(fd >= 0);
			path = name;
			const bool written = write(fd, bytes.data(), bytes.size()) == (ssize_t) bytes.size();
			close(fd);
			REQUIRE(written);
		}
		~ArchiveFile() { unlink(path.c_str()); }

		std::string path;

	private:
		ArchiveFile(const ArchiveFile &);
		ArchiveFile &operator=(const ArchiveFile &);
};

std::string padded(std::string data)
{
	data.resize((data.size() + 511) / 512 * 512, '\0');
	return data;
}

// A name of n bytes in parts of no more than 200.
std::string nameOf(size_t n)
{
	std::string out;
	while (out.size() < n)
		out += out.size() % 200 == 199 ? '/' : 'n';
	return out;
}

std::string block(const std::string &name, char type, size_t size, const std::string &prefix = std::string())
{
	char h[512];
	memset(h, 0, sizeof(h));
	memcpy(h, name.data(), name.size() < 100 ? name.size() : 100);
	memcpy(h + 345, prefix.data(), prefix.size() < 155 ? prefix.size() : 155);
	memcpy(h + 100, "0000644", 7);
	snprintf(h + 124, 12, "%011lo", (unsigned long) size);
	h[156] = type;
	memcpy(h + 257, "ustar\0" "00", 8);
	memset(h + 148, ' ', 8);
	unsigned sum = 0;
	for (size_t i = 0; i < sizeof(h); ++i)
		sum += (unsigned char) h[i];
	snprintf(h + 148, 8, "%06o", sum);
	h[155] = ' ';
	return std::string(h, sizeof(h));
}

std::string file(const std::string &name, const std::string &data)
{
	return block(name, '0', data.size()) + padded(data);
}

// The header GNU tar puts in front of an entry whose name is too long for its own.
std::string gnuName(const std::string &name)
{
	return block("././@LongLink", 'L', name.size() + 1) + padded(name + '\0');
}

// A pax record as tar writes one: its own length first, the newline counted.
std::string record(const std::string &key, const std::string &value)
{
	const std::string body = " " + key + "=" + value + "\n";
	size_t len = body.size() + 1;
	while (std::to_string(len).size() + body.size() != len)
		++len;
	return std::to_string(len) + body;
}

std::string pax(const std::string &records)
{
	return block("PaxHeaders/x", 'x', records.size()) + padded(records);
}

std::string end()
{
	return std::string(1024, '\0');
}

// The name stands in the packed file and makes it as much longer.
std::string gzip(const std::string &data, const std::string &name = std::string())
{
	z_stream z;
	memset(&z, 0, sizeof(z));
	REQUIRE(deflateInit2(&z, 6, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) == Z_OK);
	gz_header head;
	memset(&head, 0, sizeof(head));
	head.name = (Bytef *) name.c_str();
	if (!name.empty())
		REQUIRE(deflateSetHeader(&z, &head) == Z_OK);
	std::string out(deflateBound(&z, data.size()) + name.size() + 64, '\0');
	z.next_in = (Bytef *) data.data();
	z.avail_in = data.size();
	z.next_out = (Bytef *) &out[0];
	z.avail_out = out.size();
	const int done = deflate(&z, Z_FINISH);
	out.resize(z.total_out);
	deflateEnd(&z);
	REQUIRE(done == Z_STREAM_END);
	return out;
}

// Bytes that do not compress, the same ones on every run.
std::string noise(size_t n)
{
	std::string out;
	unsigned x = 12345;
	while (out.size() < n)
	{
		x = x * 1103515245u + 12345u;
		out += (char) (x >> 16);
	}
	return out;
}

struct Answer
{
	bool taken;
	std::string why;
	std::vector<Member> members;
};

Answer read(const std::string &archive, unsigned long long max_unpacked = 1024 * 1024, size_t max_members = 100)
{
	ArchiveFile f(archive);
	Answer a;
	a.taken = readMembers(f.path, max_members, max_unpacked, "a test", a.members, a.why);
	return a;
}

bool says(const Answer &a, const char *what)
{
	return !a.taken && a.why.find(what) != std::string::npos;
}

} // namespace

TEST_CASE("an archive is read with the names its headers carry, compressed or not", "[coreapi][tarfile]")
{
	const std::string gnu = "x/g/" + nameOf(300);
	const std::string posix = "x/p/" + nameOf(395);
	const std::string plain = block("x/", '5', 0) + file("x/a", "hello") +
				  block("b", '0', 0, "x/dir") +
				  gnuName(gnu) + file(gnu.substr(0, 100), "g") +
				  pax(record("mtime", "1.5") + record("path", posix)) + file(posix.substr(0, 100), "p") +
				  end();
	const std::string both[] = { plain, gzip(plain) };
	for (size_t i = 0; i < 2; ++i)
	{
		INFO((i == 0 ? "plain" : "compressed"));
		const Answer a = read(both[i]);
		INFO(a.why);
		REQUIRE(a.taken);
		REQUIRE(a.members.size() == 5);
		REQUIRE(a.members[0].path == "x/");
		REQUIRE(a.members[0].type == '5');
		REQUIRE(a.members[1].path == "x/a");
		REQUIRE(a.members[1].size == 5);
		REQUIRE(a.members[1].names.size() == 1);
		REQUIRE(a.members[2].path == "x/dir/b");
		REQUIRE(a.members[3].path == gnu);
		REQUIRE(a.members[3].names.size() == 2);
		REQUIRE(a.members[4].path == posix);
		REQUIRE(a.members[4].names.size() == 2);
	}
}

TEST_CASE("a file that is not there holds no entry", "[coreapi][tarfile]")
{
	std::string path;
	{
		const ArchiveFile gone(end());
		path = gone.path;
	}
	Reader r(path, 10);
	Member m;
	REQUIRE(!r.opened());
	REQUIRE(r.next(m) == Reader::Broken);

	std::vector<Member> members;
	std::string why;
	REQUIRE(!readMembers(path, 10, 1024, "a test", members, why));
	REQUIRE(why == "the archive cannot be read");
}

TEST_CASE("a name is taken up to its limit, whichever header carries it", "[coreapi][tarfile]")
{
	REQUIRE(kMaxName == 1024);
	const std::string longest = nameOf(kMaxName);
	const std::string longer = nameOf(kMaxName + 1);

	const Answer gnu = read(gnuName(longest) + file("x/n", "1") + end());
	REQUIRE(gnu.taken);
	REQUIRE(gnu.members[0].path == longest);
	const Answer posix = read(pax(record("path", longest)) + file("x/n", "1") + end());
	REQUIRE(posix.taken);
	REQUIRE(posix.members[0].path == longest);

	const std::string first = file("x/a", "hello");
	const Answer gnu_longer = read(first + gnuName(longer) + file("x/n", "1") + end());
	REQUIRE(says(gnu_longer, "a name of more than 1024 bytes"));
	REQUIRE(gnu_longer.members.size() == 1);
	const Answer posix_longer = read(first + pax(record("path", longer)) + file("x/n", "1") + end());
	REQUIRE(says(posix_longer, "a name of more than 1024 bytes"));
	REQUIRE(posix_longer.members.size() == 1);

	// the limit is on the name and not on what stands beside it in the header
	const Answer comment = read(pax(record("comment", std::string(40000, 'c')) + record("path", longest)) +
				    file("x/n", "1") + end());
	REQUIRE(comment.taken);
	REQUIRE(comment.members[0].path == longest);
}

TEST_CASE("a part of a name is taken up to what a file system keeps", "[coreapi][tarfile]")
{
	REQUIRE(kMaxPart == 255);
	const std::string part(kMaxPart, 'n');
	const struct
	{
		std::string name;
		bool taken;
	} names[] = {
		{ part, true },
		{ part + "/x", true },
		{ "x/" + part, true },
		{ "x/" + part + "/" + part + "/x", true },
		{ part + "n", false },
		{ part + "n/x", false },
		{ "x/" + part + "n", false },
		{ "x/" + part + "/" + part + "n/x", false },
		{ "x/" + part + "/" + part + "n", false },
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
	{
		INFO("name " << i);
		const std::string headers[] = { gnuName(names[i].name), pax(record("path", names[i].name)) };
		for (size_t k = 0; k < 2; ++k)
		{
			INFO((k == 0 ? "a GNU long name" : "a pax path"));
			const Answer a = read(file("x/a", "hello") + headers[k] + file("x/n", "1") + end());
			REQUIRE(a.taken == names[i].taken);
			if (names[i].taken)
				REQUIRE(a.members[1].path == names[i].name);
			else
				REQUIRE(says(a, "with a part of more than 255"));
		}
	}
	// the slash a directory's name ends with is no part of it
	const Answer dir = read(gnuName("x/" + part + "/") + block("x/n/", '5', 0) + end());
	REQUIRE(dir.taken);
	REQUIRE(dir.members[0].path == "x/" + part + "/");
}

TEST_CASE("the bytes of extended headers count as those of the files do", "[coreapi][tarfile]")
{
	const std::string one = pax(record("comment", std::string(4000, 'c'))) + file("x/a", std::string(4000, 'a'));
	REQUIRE(read(one + end(), 10000).taken);
	REQUIRE(says(read(one + one + end(), 10000), "unpacks to more than a test"));
	// theirs alone, before an entry that holds nothing
	REQUIRE(says(read(pax(record("comment", std::string(12000, 'c'))) + file("x/a", "") + end(), 10000),
		     "unpacks to more than a test"));
	// the files alone, to the byte
	REQUIRE(read(file("x/a", std::string(10000, 'a')) + end(), 10000).taken);
	REQUIRE(says(read(file("x/a", std::string(10001, 'a')) + end(), 10000), "unpacks to more than a test"));
}

TEST_CASE("an extended header belongs to one entry, and an entry has one of a kind", "[coreapi][tarfile]")
{
	const std::string time = pax(record("mtime", "1.5"));
	const std::string name = pax(record("path", "x/b"));
	const std::string entry = file("x/a", "hello");
	REQUIRE(read(time + entry + end()).taken);
	REQUIRE(read(gnuName("x/a") + time + entry + end()).taken);
	REQUIRE(says(read(time + time + entry + end()), "cannot be read"));
	REQUIRE(says(read(time + name + entry + end()), "cannot be read"));
	REQUIRE(says(read(name + time + entry + end()), "cannot be read"));
	REQUIRE(says(read(gnuName("x/a") + gnuName("x/b") + entry + end()), "cannot be read"));
	// one with no entry behind it
	REQUIRE(says(read(entry + time + end()), "cannot be read"));
	REQUIRE(says(read(entry + gnuName("x/b") + end()), "cannot be read"));
}

TEST_CASE("an archive holds as many entries as are allowed, and as many extended headers", "[coreapi][tarfile]")
{
	std::string bare, extended;
	for (int i = 0; i < 4; ++i)
	{
		const std::string entry = file("x/" + std::to_string(i), "1");
		bare += entry;
		extended += (i == 0 ? gnuName("x/0") : std::string()) + pax(record("mtime", "1.5")) + entry;
	}
	REQUIRE(read(bare + end(), 1024 * 1024, 4).taken);
	REQUIRE(says(read(bare + end(), 1024 * 1024, 3), "more names than a test"));
	// five of them before four entries
	REQUIRE(read(extended + end(), 1024 * 1024, 5).taken);
	REQUIRE(says(read(extended + end(), 1024 * 1024, 4), "more names than a test"));
}

TEST_CASE("a compressed archive that is cut or changed is refused, whatever its size", "[coreapi][tarfile]")
{
	const size_t sizes[] = { 0, 1, 512, 640, 7168, 8192, 14848, 16384, 33333, 100000 };
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
	{
		for (int kind = 0; kind < 2; ++kind)
		{
			INFO(sizes[i] << (kind == 0 ? " bytes that compress" : " bytes that do not"));
			const std::string data = kind == 0 ? std::string(sizes[i], 'a') : noise(sizes[i]);
			const std::string whole = gzip(file("x/a", data) + end());
			REQUIRE(read(whole).taken);

			// the eight bytes behind the data are its check sum and its length
			for (size_t cut = 1; cut <= 9; ++cut)
			{
				INFO(cut << " bytes cut off");
				REQUIRE(says(read(whole.substr(0, whole.size() - cut)), "is damaged"));
			}
			for (size_t back = 1; back <= 8; ++back)
			{
				INFO("byte " << back << " from the end changed");
				std::string changed = whole;
				changed[changed.size() - back] ^= 0x10;
				REQUIRE(says(read(changed), "is damaged"));
			}
		}
	}
}

TEST_CASE("a byte changed in the data of a compressed archive is found, wherever it is", "[coreapi][tarfile]")
{
	const std::string whole = gzip(file("x/a", noise(60000)) + end());
	REQUIRE(whole.size() > 60000);
	for (size_t at = 1000; at < 60000; at += 1000)
	{
		INFO("byte " << at);
		std::string changed = whole;
		changed[at] ^= 0x01;
		REQUIRE(says(read(changed), "is damaged"));
	}
}

TEST_CASE("what follows the end of an archive is read through and is no part of it", "[coreapi][tarfile]")
{
	const std::string one = file("x/a", "hello") + end();
	const std::string behind[] = {
		std::string(10240 - one.size(), '\0'),	// up to a record, as tar fills it
		noise(65536 - one.size()),		// up to where a buffer may be full
		std::string("no block at all"),
		file("x/b", "left out") + end(),
		noise(50000),
	};
	for (size_t i = 0; i < sizeof(behind) / sizeof(behind[0]); ++i)
	{
		INFO("what follows, number " << i);
		const std::string all = one + behind[i];
		const Answer plain = read(all);
		REQUIRE(plain.taken);
		REQUIRE(plain.members.size() == 1);
		const std::string packed = gzip(all);
		const Answer compressed = read(packed);
		REQUIRE(compressed.taken);
		REQUIRE(compressed.members.size() == 1);
		REQUIRE(says(read(packed.substr(0, packed.size() - 4)), "is damaged"));
	}
	// behind what gzip packed, not packed itself
	REQUIRE(read(gzip(one) + std::string(3000, '\0')).taken);
	REQUIRE(read(gzip(one) + noise(3000)).taken);

	// as long as the archive itself may be, and no longer
	REQUIRE(read(gzip(one + std::string(20000, '\0')), 20000).taken);
	REQUIRE(says(read(gzip(one + std::string(20001, '\0')), 20000), "unpacks to more than a test"));
}

TEST_CASE("an archive packed in parts is read as one, and each part has to be whole", "[coreapi][tarfile]")
{
	const std::string data = noise(30000);
	const std::string all = file("x/a", data) + file("x/b", "hello") + end();
	// in the middle of a file, between two blocks, ahead of the end, and behind it
	const size_t cuts[] = { 1, 700, 512 + 30208, 512 + 30208 + 1024, all.size() };
	for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); ++i)
	{
		INFO("the first part holds " << cuts[i] << " bytes");
		const std::string first = gzip(all.substr(0, cuts[i]));
		const std::string second = gzip(all.substr(cuts[i]));
		const Answer whole = read(first + second);
		REQUIRE(whole.taken);
		REQUIRE(whole.members.size() == 2);
		REQUIRE(whole.members[0].size == data.size());
		REQUIRE(whole.members[1].path == "x/b");
		REQUIRE(read(first + gzip("") + second).taken);

		for (size_t back = 1; back <= 8; ++back)
		{
			INFO("byte " << back << " from the end of a part changed");
			std::string changed = first;
			changed[changed.size() - back] ^= 0x10;
			REQUIRE(says(read(changed + second), "is damaged"));
			changed = second;
			changed[changed.size() - back] ^= 0x10;
			REQUIRE(says(read(first + changed), "is damaged"));
		}
		REQUIRE(says(read(first + second.substr(0, second.size() - 4)), "is damaged"));
	}
	/* The two bytes the second part begins with may be read one after the
	   other, wherever the reader's own buffer ends. */
	const std::string head = file("x/a", "hello");
	const size_t least = gzip(head, "n").size();
	for (size_t size = 1024; size <= 131072; size *= 2)
		for (size_t less = 0; less < 3; ++less)
		{
			INFO("a first part of " << size << " bytes less " << less);
			const std::string first = gzip(head, std::string(size - less - least + 1, 'n'));
			REQUIRE(first.size() == size - less);
			REQUIRE(read(first + gzip(end())).taken);
		}

	// a part that is none leaves the archive without its end
	std::string other = gzip(all.substr(700));
	other[0] ^= 0x10;
	REQUIRE(says(read(gzip(all.substr(0, 700)) + other), "cannot be read"));
}
