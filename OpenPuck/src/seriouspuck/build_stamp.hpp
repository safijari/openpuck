#pragma once
// Which build of the XS firmware this image is. tools/xs-stamp.py finds the
// magic in the finished image and fills in the rest; the panel compares it with
// the images it offers.

#include <cstdint>

namespace seriouspuck
{

struct BuildStamp {
	uint32_t id = 0; // 0 = not stamped, or not reported
	uint32_t time = 0; // Unix time
};

BuildStamp build_stamp();

} // namespace seriouspuck
