/*
 * accept4.h - lets a case have accept4() fail
 *
 * Copyright (C) 2026 Tuxbox-Project (accept with close-on-exec, tests)
 *
 * License: GPL-2.0-or-later
 */

#ifndef __test_support_accept4_h__
#define __test_support_accept4_h__

/* While an object of this lives, every accept4() of the program fails with
   err and leaves the connection in the queue: ENOSYS is a kernel without the
   call. One at a time. */
class Accept4Fails
{
	public:
		explicit Accept4Fails(int err);
		~Accept4Fails();

		// How many calls failed so far.
		unsigned long calls() const;

	private:
		Accept4Fails(const Accept4Fails &);
		Accept4Fails &operator=(const Accept4Fails &);
};

#endif
