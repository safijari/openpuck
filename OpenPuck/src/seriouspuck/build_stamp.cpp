#include "build_stamp.hpp"

namespace seriouspuck
{

namespace
{
struct Slot {
	char magic[8];
	uint32_t id, time;
};
// volatile: the values are not the ones the compiler sees.
__attribute__((used))
const volatile Slot kSlot = { { 'X', 'S', 'S', 'T', 'A', 'M', 'P', '1' },
			      0,
			      0 };
} // namespace

BuildStamp build_stamp()
{
	BuildStamp s;
	s.id = kSlot.id;
	s.time = kSlot.time;
	return s;
}

} // namespace seriouspuck
