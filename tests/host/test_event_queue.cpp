#include "event_queue.h"
#include "haptics.h"
#include "host.h"

struct EventQueueTest {
	template <typename Queue>
	static void corrupt(Queue &queue, uint8_t head, uint8_t count)
	{
		queue.m_head = head;
		queue.m_count = count;
	}
};

typedef EventQueue<int, 3, WhenFull::DropOldest> DropOldestQueue;
typedef EventQueue<int, 3, WhenFull::DropNewest> DropNewestQueue;

static DropOldestQueue oldest;
static DropNewestQueue newest;

template <typename Queue> static bool push(Queue &queue, int value)
{
	return queue.push([value](int &item) { item = value; });
}

template <typename Queue>
static void expectDrained(Queue &queue, std::vector<int> expected)
{
	for (int value : expected) {
		int item = -1;
		CHECK(queue.pop(item));
		CHECK_EQ(item, value);
	}
	int untouched = -1;
	CHECK(!queue.pop(untouched));
	CHECK_EQ(untouched, -1);
	CHECK(queue.empty());
}

TEST(queue_starts_empty)
{
	int item = -1;
	DropOldestQueue::Ticket ticket = 0;
	CHECK(oldest.empty());
	CHECK(!oldest.pop(item));
	CHECK(!oldest.peek(item, ticket));
	CHECK_EQ(item, -1);
	oldest.forEach([](int &) { CHECK(false); });
}

TEST(queue_keeps_order_across_many_wraps)
{
	int next = 0;
	for (int round = 0; round < 1000; round++) {
		// Never a multiple of the capacity, so every start index occurs
		CHECK(push(oldest, next));
		CHECK(push(oldest, next + 1));
		CHECK(!oldest.empty());
		expectDrained(oldest, { next, next + 1 });
		next += 2;
	}
}

TEST(queue_holds_exactly_its_capacity)
{
	for (int i = 0; i < 3; i++)
		CHECK(push(newest, i));
	expectDrained(newest, { 0, 1, 2 });
	for (int i = 0; i < 3; i++)
		CHECK(push(oldest, i));
	expectDrained(oldest, { 0, 1, 2 });
}

TEST(queue_drop_oldest_keeps_the_latest_entries)
{
	for (int i = 0; i < 5; i++)
		CHECK(push(oldest, i));
	expectDrained(oldest, { 2, 3, 4 });
}

TEST(queue_drop_newest_refuses_without_calling_fill)
{
	for (int i = 0; i < 3; i++)
		CHECK(push(newest, i));
	CHECK(!newest.push([](int &) { CHECK(false); }));
	expectDrained(newest, { 0, 1, 2 });
}

TEST(queue_commit_removes_the_peeked_entry)
{
	push(oldest, 1);
	push(oldest, 2);
	int item = -1;
	DropOldestQueue::Ticket ticket = 0;
	CHECK(oldest.peek(item, ticket));
	CHECK_EQ(item, 1);
	// Peeking alone removes nothing
	CHECK(oldest.peek(item, ticket));
	CHECK_EQ(item, 1);
	CHECK(oldest.commit(ticket));
	CHECK(!oldest.commit(ticket));
	expectDrained(oldest, { 2 });
}

TEST(queue_commit_ignores_an_entry_that_was_dropped)
{
	for (int i = 0; i < 3; i++)
		push(oldest, i);
	int item = -1;
	DropOldestQueue::Ticket ticket = 0;
	CHECK(oldest.peek(item, ticket));
	push(oldest, 3);
	CHECK(!oldest.commit(ticket));
	expectDrained(oldest, { 1, 2, 3 });
}

TEST(queue_commit_ignores_an_entry_that_was_cleared)
{
	push(oldest, 1);
	int item = -1;
	DropOldestQueue::Ticket ticket = 0;
	CHECK(oldest.peek(item, ticket));
	oldest.clear();
	CHECK(oldest.empty());
	CHECK(!oldest.commit(ticket));
	push(oldest, 2);
	CHECK(!oldest.commit(ticket));
	expectDrained(oldest, { 2 });
}

TEST(queue_for_each_edits_in_place)
{
	// Two drops first, so the entries wrap past the end of the array
	for (int i = 0; i < 5; i++)
		push(oldest, i);
	std::vector<int> seen;
	oldest.forEach([&](int &item) {
		seen.push_back(item);
		if (item == 3)
			item = 30;
	});
	CHECK(seen == std::vector<int>({ 2, 3, 4 }));
	expectDrained(oldest, { 2, 30, 4 });
}

// Corrupt the indices, run `use`, and expect an empty working queue and one
// reported fault.
template <typename Use>
static void expectRecovery(uint8_t head, uint8_t count, Use use)
{
	uint16_t faults = g_ringFault;
	push(oldest, 1);
	EventQueueTest::corrupt(oldest, head, count);
	use();
	CHECK_EQ(g_ringFault, faults + 1);
	CHECK(oldest.empty());
	push(oldest, 2);
	expectDrained(oldest, { 2 });
	CHECK_EQ(g_ringFault, faults + 1);
}

TEST(queue_recovers_from_corrupt_indices)
{
	for (auto bad : { std::pair<int, int>(3, 1), { 0, 4 }, { 255, 255 } }) {
		expectRecovery(bad.first, bad.second, [] {
			int item = -1;
			CHECK(!oldest.pop(item));
		});
		expectRecovery(bad.first, bad.second, [] {
			int item = -1;
			DropOldestQueue::Ticket ticket = 0;
			CHECK(!oldest.peek(item, ticket));
		});
		expectRecovery(bad.first, bad.second,
			       [] { CHECK(!oldest.commit(0)); });
		expectRecovery(bad.first, bad.second, [] {
			oldest.forEach([](int &) { CHECK(false); });
		});
		expectRecovery(bad.first, bad.second,
			       [] { CHECK(oldest.empty()); });
		expectRecovery(bad.first, bad.second, [] {
			CHECK(push(oldest, 5));
			expectDrained(oldest, { 5 });
		});
	}
}

static void useEveryOperation()
{
	int item = -1;
	DropOldestQueue::Ticket ticket = 0;
	auto masked = [](int &) { CHECK_EQ(__get_PRIMASK(), 1); };
	for (int i = 0; i < 4; i++)
		oldest.push(masked);
	oldest.forEach(masked);
	oldest.pop(item);
	oldest.peek(item, ticket);
	oldest.commit(ticket);
	oldest.clear();
	oldest.empty();
	oldest.pop(item);
	for (int i = 0; i < 4; i++)
		newest.push(masked);
	EventQueueTest::corrupt(oldest, 255, 255);
	oldest.empty();
}

TEST(queue_restores_the_interrupt_state)
{
	useEveryOperation();
	CHECK_EQ(__get_PRIMASK(), 0);
	__disable_irq();
	useEveryOperation();
	CHECK_EQ(__get_PRIMASK(), 1);
}
