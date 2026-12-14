#ifndef _LINK_INFRARED_H
#define _LINK_INFRARED_H

#include <gambatte.h>
#include <stdint.h>

#include <libretro.h>

#include "link_port_base.h"

/* Ticks of the gb-sio clock: twice 4194304, the Game Boy's normal CPU clock. */
#define LINK_INFRARED_CLOCK_RATE 8388608

/* A Game Boy Color's infrared port carried by the frontend's link bus.
 *
 * The same bus the link cable rides, on a port of its own, because it is a
 * different thing joining different machines: a lead goes where it is pushed
 * in, and light goes wherever the top of the handheld is pointing. What the
 * port is "cabled" to is the frontend's decision here as there -- two units
 * facing each other is its to judge -- and with nothing in view the bus grants
 * without bound and the receiver sees the dark it always saw.
 *
 * WHAT CROSSES. One message, gbc-ir's LEVEL: this machine's LED changed, and
 * when. There is no byte, no clock and no handshake to carry, because the
 * hardware has none -- RP is a lamp and an eye, and every protocol over it is
 * the game flashing the one and timing the other against its own timer.
 * Pokemon tells a 0 from a 1 by whether the gap between two flashes is 183 or
 * 366 microseconds, so the one thing this must not do is move two edges by
 * different amounts.
 *
 * Which is why every edge of a burst is stamped the same distance after it
 * happened, and lands at that stamp: a flash arriving late is still exactly
 * as long as it was sent.
 *
 * WHAT DOES NOT. The receiver's own behaviour -- it warms up, and it stops
 * seeing a light that stays on -- is not modelled, nor is a unit seeing its own
 * LED. Neither is anything that is not another Game Boy Color: a television
 * remote, a Pocket Pikachu, or the port a HuC1 or HuC3 cartridge carries.
 */
class LinkInfrared : public gambatte::InfraredIO, public LinkPortBase
{
	public:
		LinkInfrared();
		virtual ~LinkInfrared();

		/* LinkPort. */
		virtual void ask(uint64_t tick, uint64_t frameEnd, uint64_t &safe, uint64_t &request);
		virtual void running(uint64_t tick);
		virtual void saveState(LinkStateOut &out) const;
		virtual void loadState(LinkStateIn &in);
		virtual void forget();

		/* InfraredIO. */
		virtual void begin(unsigned long cc, bool doubleSpeed);
		virtual void write(unsigned long cc, bool doubleSpeed, unsigned char rp);
		virtual bool lit(unsigned long cc, bool doubleSpeed);
		virtual void restored(unsigned char rp);

	protected:
		/* LinkPortBase. */
		virtual void attached();
		virtual void detached();
		virtual void membership();
		virtual void received(uint64_t tick, unsigned from,
		                      const unsigned char *data, size_t len);
		virtual void due();

	private:
		/* A peer's LED changing, held until this machine's clock reaches the
		 * tick it lands at. */
		struct Edge
		{
			uint64_t tick;
			unsigned char from;
			unsigned char on;
		};

		/* Room for a peer toggling its LED as fast as a Game Boy can write a
		 * register, for as long as an idle horizon lasts. */
		enum { EDGE_MAX = 1024 };

		void tell();
		void wire(bool on);
		void queue(const Edge &edge);
		void apply(const Edge &edge);
		void applyDue();
		void forgetPeers();
		bool hot() const;

		/* How far ahead this machine promises not to flash: short while the
		 * port is in use and long while it is not. The promise outlives the
		 * horizon that made it: one given while idle still binds the first
		 * flash after the port wakes. */
		uint64_t horizon_;

		/* RP as last written, the LED out of it, and the LED as the peers
		 * were last told it is. The two differ when RP changed between
		 * chunks, as a reset or a load changes it, or with nobody in view;
		 * the peers are told as the next chunk starts. */
		unsigned char rp_;
		bool led_;
		bool told_;

		/* How far after an edge it is stamped: the latency, unless a promise
		 * made while idle reaches further, and then that for the rest of the
		 * burst, so the next edge moves by as much as this one. */
		uint64_t delay_;
		uint64_t lastEdge_;
		bool edgeSeen_;

		/* Which peers' LEDs are lit, a bit each, as of this machine's clock. */
		unsigned lit_;

		Edge edges_[EDGE_MAX];
		unsigned edgeHead_;
		unsigned edgeCount_;
		bool overflowed_;
};

#endif
