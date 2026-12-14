#ifndef _LINK_PORT_BASE_H
#define _LINK_PORT_BASE_H

#include <stddef.h>
#include <stdint.h>

#include <libretro.h>

#include "link_ports.h"

/* What every link port driver keeps alike: the attachment, the membership
 * last read, the machine's clock in link ticks, and the promise and stamps
 * it has given. A driver adds the wire it emulates. */
class LinkPortBase : public LinkPort
{
	public:
		/* Remember the bus, or NULL for none. Called once, from retro_init. */
		void setInterface(const struct retro_link_interface *link, unsigned port);
		bool available() const { return link_ != 0; }

		bool start();
		void stop();
		bool started() const { return handle_ != 0; }

		/* LinkPort. */
		virtual retro_link_port_t *handle() const { return handle_; }
		virtual bool onBus() const { return handle_ != 0 && onBus_; }
		virtual void answered(uint64_t tick, uint64_t grant, uint32_t wakeFlags);
		virtual void running(uint64_t tick);
		virtual void stopped();
		virtual uint64_t dueAt() const { return RETRO_LINK_UNBOUNDED; }
		virtual void saveState(LinkStateOut &out) const;
		virtual void loadState(LinkStateIn &in);

	protected:
		LinkPortBase(const char *protocol, uint64_t clockRate, const char *name);

		/* The port was attached afresh; the membership is read after this. */
		virtual void attached() = 0;
		virtual void detached() = 0;

		/* Whether the driver speaks on a bus of `count` ports. On one it does
		 * not, the port acts as if nobody else were there. */
		virtual bool carries(unsigned count) { (void)count; return true; }

		/* The membership was read again: at attach, or when the bus reported
		 * a change, which the count need not show. */
		virtual void membership() = 0;

		/* A message the last advance made receivable. `data` is the
		 * frontend's copy, gone when this returns. */
		virtual void received(uint64_t tick, unsigned from,
		                      const unsigned char *data, size_t len) = 0;

		/* The clock has moved up to the machine's tick: act on what is due. */
		virtual void due() = 0;

		unsigned peers() const { return peers_; }
		int busIndex() const { return index_; }

		uint64_t now() const { return now_; }
		bool inChunk() const { return running_; }

		/* anchor(): the cycle counter reads `cc` at the tick the clock
		 * stands at. note(): it reads `cc` now, and the clock moves on by
		 * the cycles since the last reading. Both do nothing between chunks. */
		void anchor(unsigned long cc);
		void note(unsigned long cc, bool doubleSpeed);

		/* The cycle counter was replaced, by a reset or a load. */
		void unanchor() { haveRaw_ = false; }

		/* Keeps the furthest promise given, and returns it. */
		uint64_t promiseTo(uint64_t tick);
		uint64_t promise() const { return promise_; }

		/* Sends to every peer at `tick`, or as soon after as the promise and
		 * the stamps before allow. */
		void broadcast(uint64_t tick, const unsigned char *msg, size_t len);

	private:
		void readPeers();
		void refreshPeers();
		void drain();

		const struct retro_link_interface *link_;
		unsigned port_;
		const char *protocol_;
		uint64_t clockRate_;
		const char *name_;
		retro_link_port_t *handle_;

		int index_;
		unsigned peers_;
		bool onBus_;

		/* The machine's place on the port's clock. A chunk starts at the tick
		 * LinkPorts gives it, and the cycle counter moves it on from there:
		 * one tick a cycle in double speed, two at normal speed. */
		uint64_t now_;
		unsigned long lastRaw_;
		bool haveRaw_;
		bool running_;

		uint64_t promise_;
		uint64_t lastStamp_;
};

#endif
