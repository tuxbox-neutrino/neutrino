/*
 * test_audioplay.cpp - the audio player at the end of the program
 *
 * Copyright (C) 2026 Tuxbox-Project (tests)
 *
 * License: GPL-2.0-or-later
 *
 * The play thread writes to the audio output, which goes at the end of the
 * program. The cases answer for the decoders behind the player. The player is
 * one for the whole program and does not come back after its shutdown(), so
 * each case goes through that in a child process, whose exit code names the
 * step that failed.
 */

#include "support/catch.hpp"

#include <atomic>
#include <thread>

#include <sys/wait.h>
#include <unistd.h>

#include <driver/abstime.h>
#include <driver/audioplay.h>

namespace
{

std::atomic<int> entered(0);	// how often the player went into a decoder
std::atomic<int> left(0);	// and came out of one
std::atomic<bool> stalls(false);

// Whether something holds within ten seconds.
template <typename Holds> bool soon(Holds holds)
{
	const int64_t end = time_monotonic_ms() + 10000;
	while (!holds())
	{
		if (time_monotonic_ms() > end)
			return false;
		usleep(1000);
	}
	return true;
}

// What the steps return in a child process, or -1 if they do not come to their end.
int inChild(int (*steps)(CAudioPlayer *, const CAudiofile *))
{
	const pid_t pid = fork();
	if (pid == 0)
	{
		const CAudiofile file("/media/a.mp3", CFile::FILE_MP3);
		alarm(60);
		_exit(steps(CAudioPlayer::getInstance(), &file));
	}
	int status = -1;
	if (pid > 0)
		waitpid(pid, &status, 0);
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

}

// Plays until it is asked to stop and takes its time then.
CBaseDec::RetCode CBaseDec::DecoderBase(CAudiofile * const, const int, SharedState * const state, time_t * const, unsigned int * const)
{
	entered++;
	while (stalls || *state != STOP_REQ)
		usleep(1000);
	usleep(100000);
	left++;
	return OK;
}

bool CBaseDec::GetMetaDataBase(CAudiofile * const, const bool)
{
	return false;
}

void CBaseDec::Init()
{
}

TEST_CASE("the audio player is out of its decoder before the program goes on to end", "[audioplay]")
{
	CHECK(inChild([](CAudioPlayer *player, const CAudiofile *file) {
		// A play and a stop, as the screen does them.
		if (!player->play(file))
			return 1;
		player->stop();
		if (entered != 1 || left != 1)
			return 2;

		if (!player->play(file) || !player->shutdown(30000))
			return 3;
		if (entered != 2 || left != 2 || player->getState() != CBaseDec::STOP)
			return 4;

		// Nothing plays after it, and there is nothing left to wait for.
		if (player->play(file) || !player->shutdown(0))
			return 5;
		return entered == 2 ? 0 : 6;
	}) == 0);
}

TEST_CASE("a decoder that stalls holds up the end of the program no longer than told", "[audioplay]")
{
	CHECK(inChild([](CAudioPlayer *player, const CAudiofile *file) {
		stalls = true;
		if (!player->play(file) || !soon([] { return entered == 1; }))
			return 1;

		// It is asked to stop even if nobody waits for it.
		if (player->shutdown(0) || player->getState() != CBaseDec::STOP_REQ)
			return 2;

		const int64_t begin = time_monotonic_ms();
		if (player->shutdown(50))
			return 3;
		const int64_t waited = time_monotonic_ms() - begin;
		if (waited < 50 || waited > 3000)
			return 4;

		// A play() does not wait for it either.
		if (player->play(file))
			return 5;
		return left == 0 ? 0 : 6;
	}) == 0);
}

TEST_CASE("a track that waits for the one before does not start after the end", "[audioplay]")
{
	CHECK(inChild([](CAudioPlayer *player, const CAudiofile *file) {
		stalls = true;
		if (!player->play(file) || !soon([] { return entered == 1; }))
			return 1;

		static std::atomic<bool> played(true);
		std::thread([player, file] { played = player->play(file); }).detach();
		if (!soon([player] { return player->getState() == CBaseDec::STOP_REQ; }))
			return 2;
		if (player->shutdown(50))
			return 3;

		stalls = false;
		if (!soon([] { return !played; }))
			return 4;
		return entered == 1 && left == 1 ? 0 : 5;
	}) == 0);
}
