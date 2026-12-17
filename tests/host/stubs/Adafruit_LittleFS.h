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
	std::map<std::string, std::vector<uint8_t> > files;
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
	size_t _pos = 0;
	bool _open = false;
	bool _writable = false;
};
}
