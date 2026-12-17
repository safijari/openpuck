#pragma once
#include <stddef.h>
#include <stdint.h>
#include <map>
#include <string>
#include <vector>

// In-memory filesystem. `files` is public so a test can plant or inspect the
// exact bytes an older firmware would have left in flash.
class Adafruit_LittleFS {
    public:
	bool begin();
	bool format();
	bool remove(char const *path);
	bool rename(char const *from, char const *to);
	std::map<std::string, std::vector<uint8_t> > files;

	// Steps that change flash (create, write, close, remove, rename) allowed
	// before one fails; -1 never fails.
	int stepsBeforeFailure = -1;
	enum {
		FAIL_ONCE,
		// every later step fails too
		POWER_CUT,
		// and the half-erased page made begin() reformat everything
		POWER_CUT_MID_ERASE,
	} failure = FAIL_ONCE;
	unsigned steps = 0;
	bool step();
};

namespace Adafruit_LittleFS_Namespace
{
enum {
	FILE_O_READ = 0,
	FILE_O_WRITE = 1,
};

class File {
    public:
	explicit File(Adafruit_LittleFS &fs);
	bool open(char const *path, uint8_t mode);
	size_t write(uint8_t const *buf, size_t len);
	int read(void *buf, uint16_t len);
	void close();

    private:
	Adafruit_LittleFS &_fs;
	std::string _path;
	std::vector<uint8_t> _pending;
	size_t _pos = 0;
	bool _open = false;
	bool _writable = false;
	bool _dirty = false;
};
}
