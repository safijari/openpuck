// event_queue.h -- the one fixed-capacity FIFO used to pass data between the main loop and the USB task.
//
// Every operation masks interrupts, so any context may call any of them, with any number of writers. The
// callbacks given to push() and forEach() therefore run with interrupts masked: they may only touch memory,
// never USB, radio, flash or serial.
//
// Declare queues with static storage. The USB task has only ~800 bytes of stack.
#pragma once
#include <Arduino.h>
#include <stdint.h>

// Called with the IrqLock held when a queue finds its own indices corrupted and empties itself. Defined in
// haptics.cpp, which counts it in g_ringFault.
void eventQueueFault();

// The only lock the queues use. Masks interrupts for its lifetime, then restores the previous state, so it is
// safe inside code that has already masked them. The CMSIS intrinsics are also compiler barriers, which is all
// the ordering a single-core chip needs.
//
// On a multicore chip, masking stops only the local core. A port must also take a spinlock here after masking
// and release it before restoring, with acquire/release memory barriers. One global spinlock is enough, and the
// queue itself does not change. To keep that possible, never construct an IrqLock or call a queue operation
// while already holding one, including from a push() or forEach() callback: a spinlock would deadlock.
class IrqLock {
    public:
	IrqLock()
		: m_primask(__get_PRIMASK())
	{
		__disable_irq();
	}
	~IrqLock()
	{
		__set_PRIMASK(m_primask);
	}
	IrqLock(const IrqLock &) = delete;
	IrqLock &operator=(const IrqLock &) = delete;

    private:
	uint32_t m_primask;
};

enum class WhenFull { DropOldest, DropNewest };

// Holds up to `Capacity` entries (all of them usable).
template <typename T, uint8_t Capacity, WhenFull Policy> class EventQueue {
	// m_head + m_count must fit in uint8_t
	static_assert(Capacity > 0 && Capacity < 128, "bad queue capacity");

    public:
	// Identifies the entry peek() returned, so commit() cannot remove a different one.
	typedef uint32_t Ticket;

	// Calls fill(T &) to write the new entry in place. The entry still holds old data, so fill must set
	// every field. Returns false if the queue was full and the new entry was dropped (DropNewest only).
	template <typename Fill> bool push(Fill fill)
	{
		IrqLock lock;
		validate();
		if (m_count == Capacity) {
			if (Policy == WhenFull::DropNewest)
				return false;
			removeOldest();
		}
		fill(m_items[index(m_count)]);
		m_count++;
		return true;
	}

	// Copies the oldest entry to `out` and removes it. Returns false if the queue is empty.
	bool pop(T &out)
	{
		IrqLock lock;
		validate();
		if (!m_count)
			return false;
		out = m_items[m_head];
		removeOldest();
		return true;
	}

	// Copies the oldest entry to `out` but keeps it queued until commit(ticket).
	bool peek(T &out, Ticket &ticket)
	{
		IrqLock lock;
		validate();
		if (!m_count)
			return false;
		out = m_items[m_head];
		ticket = m_headId;
		return true;
	}

	// Removes the peeked entry. Returns false, changing nothing, if it has already left the queue.
	bool commit(Ticket ticket)
	{
		IrqLock lock;
		validate();
		if (!m_count || ticket != m_headId)
			return false;
		removeOldest();
		return true;
	}

	// Calls edit(T &) on every entry, oldest first.
	template <typename Edit> void forEach(Edit edit)
	{
		IrqLock lock;
		validate();
		for (uint8_t i = 0; i < m_count; i++)
			edit(m_items[index(i)]);
	}

	void clear()
	{
		IrqLock lock;
		reset();
	}

	bool empty()
	{
		IrqLock lock;
		validate();
		return !m_count;
	}

    private:
	friend struct EventQueueTest;

	uint8_t index(uint8_t offset) const
	{
		return (uint8_t)((m_head + offset) % Capacity);
	}

	void removeOldest()
	{
		m_head = index(1);
		m_count--;
		m_headId++;
	}

	void reset()
	{
		m_head = 0;
		m_count = 0;
		m_headId++;
	}

	// A stray write to the indices must not send an access out of bounds or spin a loop with interrupts
	// masked, which only the watchdog could end.
	void validate()
	{
		if (m_head < Capacity && m_count <= Capacity)
			return;
		reset();
		eventQueueFault();
	}

	T m_items[Capacity] = {};
	uint8_t m_head = 0; // index of the oldest entry
	uint8_t m_count = 0;
	Ticket m_headId = 0; // changes whenever the oldest entry leaves
};
