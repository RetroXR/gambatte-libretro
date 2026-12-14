#ifndef _LINK_SERIAL_H
#define _LINK_SERIAL_H

#include <gambatte.h>
#include <stdint.h>

#include <libretro.h>

#include "link_port_base.h"

/* Twice 4194304, the Game Boy's normal CPU clock. */
#define LINK_SERIAL_CLOCK_RATE 8388608

/* A Game Boy link cable carried by the frontend's link bus.
 *
 * NetSerial's job done without a socket. The network version works and is the
 * only way two frontends on two machines can be joined, but it pays for that
 * with a blocking socket read in the middle of the emulation loop and with a
 * wire protocol that has no shared clock: whichever end asks first waits for
 * the other, and how long it waits is wall-clock luck. Two cores in ONE
 * process can do better, and have to -- a room where every handheld's picture
 * is drawn into the same frame cannot afford one of them stalling on a socket,
 * and a netplay session replaying the same inputs on two peers has to reach the
 * same answer both times.
 *
 * WHAT CROSSES. A Game Boy's serial port is two machines and one wire, and
 * unlike a Game Boy Advance's it has no notion of a parent: whichever unit
 * selects the internal clock (SC bit 0) drives the transfer, and that is a
 * choice the GUEST makes, both ends being identical hardware. So there are only
 * two messages, the gb-sio protocol's: a machine says what its serial register
 * holds and whether it is armed (STATE), and a machine that clocks a transfer
 * says so (CLOCK). Everything else -- which end is master, how long a byte
 * takes, when the interrupt fires -- each end decides for itself out of what it
 * already knows, exactly as the hardware does.
 *
 * WHAT DOES NOT. The four-player adapter, the Super Game Boy's link and the
 * Game Boy Printer are not carried: gambatte emulates none of them, and a bus
 * that quietly joined three Game Boys would produce transfers no real cable
 * could. Anything past a pair is refused, and both machines fall back to the
 * 0xFF an unanswered cable gives.
 */
class LinkSerial : public gambatte::SerialIO, public LinkPortBase
{
	public:
		LinkSerial();
		virtual ~LinkSerial();

		/* The console's reset button. The cable stays plugged in and the port
		 * keeps its ticks, its promise and what the peer has sent; only this
		 * machine's own side of the wire starts again, with its registers. */
		void reset();

		/* LinkPort. */
		virtual void ask(uint64_t tick, uint64_t frameEnd, uint64_t &safe, uint64_t &request);
		virtual uint64_t dueAt() const;
		virtual void running(uint64_t tick);
		virtual void stopped();
		virtual void saveState(LinkStateOut &out) const;
		virtual void loadState(LinkStateIn &in);
		virtual void forget();

		/* SerialIO. */
		virtual bool check(unsigned char out, unsigned char &in, bool &fastCgb);
		virtual unsigned char send(unsigned char data, bool fastCgb);
		virtual void tick(unsigned long cc, bool doubleSpeed,
		                  unsigned char sb, unsigned char sc);

	protected:
		/* LinkPortBase. */
		virtual void attached();
		virtual void detached();
		virtual bool carries(unsigned count);
		virtual void membership();
		virtual void received(uint64_t tick, unsigned from,
		                      const unsigned char *data, size_t len);
		virtual void due();

	private:
		/* A message from a peer, held until this machine's clock reaches the
		 * tick it lands at. When it was received is a matter of grants; when
		 * its tick comes round is the same in every run. */
		struct Pending
		{
			uint64_t tick;
			unsigned char type;
			unsigned char sb;
			unsigned char flags;
		};

		enum { PENDING_MAX = 16 };

		void publish(unsigned char sb, unsigned char sc);
		void queue(const Pending &msg);
		void apply(const Pending &msg);
		void applyDue();
		void settle();
		uint64_t transferTicks(bool fastCgb) const;
		void clocked(uint64_t tick);
		bool inUse() const;
		void wire(uint64_t tick, unsigned char type, unsigned char sb, unsigned char flags);

		/* Whether a CPU cycle was a half-length one at the last reading. */
		bool doubleSpeed_;

		/* The first report of a chunk, and the check that comes with it. A
		 * transfer clocked by the peer starts there and nowhere else: a chunk
		 * starts at a tick the link fixes, where the machine's own events fall
		 * wherever a loaded state puts them. */
		bool atStart_;
		bool checkable_;

		/* How far ahead of itself this machine promises not to send, and so
		 * how late each message lands and how far it runs between advances. */
		uint64_t horizon_;
		bool fastSeen_;

		/* The last clock on the wire, either way: whether the cable is in use. */
		uint64_t lastClock_;
		bool clockSeen_;

		/* The peer's serial register, as its last STATE to land has it. */
		unsigned char peerSb_;
		bool peerArmed_;

		/* The last STATE this machine sent, so a game polling its own
		 * registers does not flood the wire with the same one. */
		unsigned char lastSb_;
		unsigned char lastFlags_;
		bool published_;

		/* A transfer this machine is in, either end: its register is being
		 * shifted through and holds nothing a peer should read. */
		uint64_t busyUntil_;
		bool busy_;

		/* A CLOCK from the peer that has landed and not been taken. */
		bool clockReady_;
		uint64_t clockAt_;
		unsigned char clockSb_;
		bool clockFast_;

		Pending pending_[PENDING_MAX];
		unsigned pendingCount_;
};

#endif
