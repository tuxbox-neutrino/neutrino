/*
 * cam_sim.h - a stand-in for CI modules, for tests without a module
 *
 * Copyright (C) 2026 Thilo Graf
 *
 * License: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * Compiled only where ENABLE_TESTING is defined (--enable-testing).
 */

#ifndef __cam_sim_h__
#define __cam_sim_h__

#include "cam_port.h"

/* The stand-in that takes the place of the modules where the environment
   names a scenario (NEUTRINO_CAM_SIM); NULL without one, and where the
   scenario cannot be read. */
CCamPort *createCamSim();

#endif
