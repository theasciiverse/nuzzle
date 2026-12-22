/*
 * MIT License
 *
 * Copyright (c) 2020 dead-end
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <limits.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#endif

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <stdint.h>
#endif

#include "common.h"
#include "file_system.h"

/*******************************************************************************
 * The function checks whether a system file entry exists or not. The entry can
 * be a file (true) or a directory (false).
 *
 * (unit tested)
 ******************************************************************************/

bool fs_entry_exists(const char *path, const bool reg_file) {
	struct stat sb;

	const int stat_result = stat(path, &sb);

	//
	// Stat returns an error if no file system entry exists.
	//
	if (stat_result == -1) {

		//
		// Ensure that there is no other error (example: ELOOP Too many symbolic
		// links)
		//
		if (errno == ENOENT) {
			log_debug("Path: %s errno: %s", path, strerror(errno));
			return false;
		}

		log_exit("Unable to check directory: %s", strerror(errno));
	}

	//
	// The file system exists, so we have to check whether it is a file.
	//
	else if (reg_file) {
		return S_ISREG(sb.st_mode);
	}

	//
	// The file system exists, so we have to check whether it is a directory.
	//
	else {
		return S_ISDIR(sb.st_mode);
	}
}

/******************************************************************************
 * The function writes the user specific nuzzle directory to the path. This is
 * the nuzzle folder in the XDG data directory:
 *
 *   $XDG_DATA_HOME/nuzzle (default: $HOME/.local/share/nuzzle)
 *
 * An existing $HOME/.nuzzle from an older version is used as it is.
 *****************************************************************************/

void fs_nuzzle_dir_get(char *path, const int size) {

	//
	// Get the home directory.
	//
	const char *homedir;

#ifdef _WIN32
	//
	// Asciiverse: on Windows the nuzzle folder is %APPDATA%\nuzzle.
	//
	if ((homedir = getenv("APPDATA")) == NULL || homedir[0] == '\0') {
		log_exit_str("APPDATA not set!");
	}
	if (snprintf(path, size, "%s/%s", homedir, NUZZLE_DATA_DIR) >= size) {
		log_exit_str("Path is too long!");
	}
	return;
#endif

	if ((homedir = getenv("HOME")) == NULL || homedir[0] == '\0') {
		log_exit_str("Home directory not found!");
	}

	//
	// An existing $HOME/.nuzzle is kept.
	//
	if (snprintf(path, size, "%s/%s", homedir, NUZZLE_CFG_DIR_HOME) >= size) {
		log_exit_str("Path is too long!");
	}

	if (fs_entry_exists(path, CHECK_DIR)) {
		return;
	}

	//
	// The XDG data directory, which has to be an absolute path.
	//
	const char *datadir = getenv("XDG_DATA_HOME");

	int len;

	if (datadir != NULL && datadir[0] == '/') {
		len = snprintf(path, size, "%s/%s", datadir, NUZZLE_DATA_DIR);
	} else {
		len = snprintf(path, size, "%s/.local/share/%s", homedir, NUZZLE_DATA_DIR);
	}

	if (len >= size) {
		log_exit_str("Path is too long!");
	}
}

/******************************************************************************
 * The function creates the nuzzle directory with its parents if necessary.
 *****************************************************************************/

void fs_nuzzle_dir_ensure() {
	char path[PATH_MAX];

	//
	// Get the nuzzle directory.
	//
	fs_nuzzle_dir_get(path, PATH_MAX);

	//
	// Create each missing directory of the path.
	//
	for (char *ptr = path + 1; ; ptr++) {

		if (*ptr != '/' && *ptr != '\0') {
			continue;
		}

		const char tmp = *ptr;
		*ptr = '\0';

#ifdef _WIN32
		if (!fs_entry_exists(path, CHECK_DIR) && _mkdir(path) == -1 && errno != EEXIST) {
#else
		if (!fs_entry_exists(path, CHECK_DIR) && mkdir(path, S_IRWXU) == -1 && errno != EEXIST) {
#endif
			log_exit("Unable to create directory: %s - %s", path, strerror(errno));
		}

		*ptr = tmp;

		if (tmp == '\0') {
			break;
		}
	}
}

/******************************************************************************
 * The function writes the directory of the nuzzle executable to the path. It
 * returns false if it cannot be found.
 *****************************************************************************/

static bool fs_exe_dir_get(char *path, const int size) {

#if defined(__APPLE__)
	uint32_t len = size;

	if (_NSGetExecutablePath(path, &len) != 0) {
		return false;
	}
#elif defined(_WIN32)
	const DWORD len = GetModuleFileNameA(NULL, path, size);

	if (len == 0 || len >= (DWORD) size) {
		return false;
	}

	for (char *p = path; *p != '\0'; p++) {
		if (*p == '\\') {
			*p = '/';
		}
	}
#else
	const ssize_t len = readlink("/proc/self/exe", path, size - 1);

	if (len <= 0) {
		return false;
	}

	path[len] = '\0';
#endif

	char *slash = strrchr(path, '/');
	if (slash == NULL) {
		return false;
	}

	*slash = '\0';

	return true;
}

/*******************************************************************************
 * The function checks the nuzzle configuration directories for a given file.
 * The function returns true if the file was found in one of the directories and
 * copies the path to the path parameter and returns true. The function returns
 * false if the file was not found.
 ******************************************************************************/

bool fs_get_cfg_file(const char *name, char *path, const int size) {

	//
	// check: cfg/<file>
	//
	if (snprintf(path, size, "%s/%s", NUZZLE_CFG_DIR_REL, name) >= size) {
		log_exit("Truncated: %s/%s", NUZZLE_CFG_DIR_REL, name);
	}

	if (fs_entry_exists(path, CHECK_FILE)) {
		log_debug("File exists: %s", path);
		return true;
	}

	//
	// check: <nuzzle data dir>/<file>
	//
	char tmp[PATH_MAX];
	fs_nuzzle_dir_get(tmp, PATH_MAX);

	if (snprintf(path, size, "%s/%s", tmp, name) >= size) {
		log_exit("Truncated: %s/%s", tmp, name);
	}

	if (fs_entry_exists(path, CHECK_FILE)) {
		log_debug("File exists: %s", path);
		return true;
	}

	//
	// check: <dir of the executable>/cfg/<file>
	//
	if (fs_exe_dir_get(tmp, PATH_MAX)) {

		if (snprintf(path, size, "%s/%s/%s", tmp, NUZZLE_CFG_DIR_REL, name) >= size) {
			log_exit("Truncated: %s/%s/%s", tmp, NUZZLE_CFG_DIR_REL, name);
		}

		if (fs_entry_exists(path, CHECK_FILE)) {
			log_debug("File exists: %s", path);
			return true;
		}
	}

	//
	// check: <prefix>/share/games/nuzzle/<file>
	//
	if (snprintf(path, size, "%s/%s", NUZZLE_CFG_DIR_SYS, name) >= size) {
		log_exit("Truncated: %s/%s", NUZZLE_CFG_DIR_SYS, name);
	}

	if (fs_entry_exists(path, CHECK_FILE)) {
		log_debug("File exists: %s", path);
		return true;
	}

	//
	// At this point we did not found a matching file.
	//
	return false;
}
