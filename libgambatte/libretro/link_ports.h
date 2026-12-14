#ifndef _LINK_PORTS_H
#define _LINK_PORTS_H

#include <stddef.h>
#include <stdint.h>

#include <libretro.h>

/* Little-endian fields of a save state record. With no buffer the writer
 * only counts, which is how a record's size is found. */
class LinkStateOut
{
	public:
		explicit LinkStateOut(unsigned char *to) : to_(to), size_(0) {}

		void u8(unsigned value)
		{
			if (to_)
				to_[size_] = (unsigned char)value;
			size_++;
		}

		void u32(uint32_t value)
		{
			unsigned i;

			for (i = 0; i < 4; i++)
				u8((value >> (8 * i)) & 0xFF);
		}

		void u64(uint64_t value)
		{
			u32((uint32_t)value);
			u32((uint32_t)(value >> 32));
		}

		void zeros(size_t count)
		{
			while (count--)
				u8(0);
		}

		size_t size() const { return size_; }

	private:
		unsigned char *to_;
		size_t size_;
};

class LinkStateIn
{
	public:
		explicit LinkStateIn(const unsigned char *from) : from_(from) {}

		unsigned u8() { return *from_++; }

		uint32_t u32()
		{
			uint32_t value = 0;
			unsigned i;

			for (i = 0; i < 4; i++)
				value |= (uint32_t)u8() << (8 * i);
			return value;
		}

		uint64_t u64()
		{
			uint64_t value = u32();

			return value | ((uint64_t)u32() << 32);
		}

		void skip(size_t count) { from_ += count; }

	private:
		const unsigned char *from_;
};

/* One port of the frontend's link bus, as LinkPorts drives it. Its ticks are
 * those of a clock at 8388608 Hz, twice the Game Boy's normal CPU clock: two
 * a CPU cycle at normal speed, one in double speed, four a sound sample in
 * either. */
class LinkPort
{
	public:
		virtual ~LinkPort() {}

		/* NULL while not attached. */
		virtual retro_link_port_t *handle() const = 0;

		/* Whether peers() gives the port an index on a bus. */
		virtual bool onBus() const = 0;

		/* The promise and the request of an advance made with the machine
		 * at `tick`, in a span that ends at `frameEnd`. */
		virtual void ask(uint64_t tick, uint64_t frameEnd, uint64_t &safe, uint64_t &request) = 0;

		/* The advance made with the machine at `tick` granted `grant`. The
		 * port takes every message it made receivable. */
		virtual void answered(uint64_t tick, uint64_t grant, uint32_t wakeFlags) = 0;

		/* The machine runs from `tick` until stopped(). What the machine
		 * reports between two chunks, as while a state is saved, is not
		 * emulation and moves nothing. */
		virtual void running(uint64_t tick) = 0;
		virtual void stopped() = 0;

		/* The tick at which the port next has something to do that the
		 * machine itself does not bring on, such as a message to apply, or
		 * RETRO_LINK_UNBOUNDED. A chunk ends at the first sample at or past
		 * it, and running() of the next does it. */
		virtual uint64_t dueAt() const = 0;

		/* The port at a frame edge, as a record of one size whatever it
		 * holds. */
		virtual void saveState(LinkStateOut &out) const = 0;
		virtual void loadState(LinkStateIn &in) = 0;

		/* A state with no record of the port was loaded: the port keeps its
		 * ticks and forgets what its peers sent. */
		virtual void forget() = 0;
};

/* The machine's place on the link while any port is attached. Every
 * retro_run then covers SPAN ticks, one Game Boy frame, whatever the LCD
 * does: a frame-start advance, chunks of emulation no longer than the grants
 * allow, and a frame-end publish. With two ports attached every advance is
 * one advance_multi call. */
class LinkPorts
{
	public:
		enum
		{
			SAMPLE_TICKS = 4,
			FRAME_SAMPLES = 35112,
			SPAN = FRAME_SAMPLES * SAMPLE_TICKS
		};

		LinkPorts();

		void setInterface(const struct retro_link_interface *link);
		void add(LinkPort *port);
		bool attached() const;

		/* The frame-start tick, plus the samples run since, the carry of the
		 * last instruction of the previous span included. */
		uint64_t tick() const;

		/* A game was loaded: the clock starts again at 0. */
		void restart();

		void frameStart();

		/* How many samples the machine may run next, at most `wanted`, and 0
		 * once it has reached the span's end. Advances as often as needed. */
		unsigned budget(unsigned wanted);
		void produced(unsigned samples);

		void frameEnd();

		/* For a save state, taken at a frame edge: the frame-start tick, the
		 * carry, then a record for each port, zeros for one not attached. */
		size_t stateSize() const;
		void saveState(unsigned char *out) const;
		void loadState(const unsigned char *in);

		/* A state with no link record was loaded. */
		void forget();

	private:
		enum { MAX_PORTS = 2 };

		void save(LinkStateOut &out) const;
		size_t recordSize(unsigned i) const;
		uint64_t reported(unsigned i, uint64_t now) const;
		void advance(bool frameStart);

		const struct retro_link_interface *link_;
		LinkPort *ports_[MAX_PORTS];
		uint64_t grant_[MAX_PORTS];
		unsigned count_;

		uint64_t start_;
		unsigned long carry_;
		unsigned long ran_;
};

#endif
