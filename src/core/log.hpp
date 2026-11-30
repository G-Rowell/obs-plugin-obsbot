/*
OBSBOT Camera Control for OBS
Copyright (C) 2026 G-Rowell

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#pragma once

/* Logging for the core layer without depending on libobs headers. */

#include <plugin-support.h>

namespace obsbot {

/* Same values as LOG_ERROR / LOG_WARNING / LOG_INFO / LOG_DEBUG in libobs. */
enum LogLevel : int {
	kLogError = 100,
	kLogWarning = 200,
	kLogInfo = 300,
	kLogDebug = 400,
};

} // namespace obsbot
