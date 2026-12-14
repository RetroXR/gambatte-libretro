#include "link_serial.h"

#include <string.h>

#include "gambatte_log.h"

/* Ticks in a serial transfer at normal speed, and at the Game Boy Color's
 * faster 262144 Hz rate: the 4096 and 128 cycles gambatte schedules, doubled
 * into link ticks. */
#define LINK_XFER_NORMAL ((uint64_t)8192)
#define LINK_XFER_FAST ((uint64_t)256)

/* How far ahead of itself a machine promises not to send, and so how late
 * every message lands and how far it runs between advances.
 *
 * A CLOCK lands on the other machine a horizon after it is sent, and that
 * machine's re-arm lands back a horizon after it is made, so the clocking end
 * finds the other armed only if the game leaves more than about two horizons
 * and an interrupt between one byte and the next. Pokemon's exchange leaves
 * about 2600 ticks, so a cable in use promises 64, a quarter of a fast
 * transfer.
 *
 * Every horizon is an advance that may wait on the peer, though, and a linked
 * pair spends most of a session with its cable silent. An idle cable promises
 * a quarter of a normal transfer, a thirty-second of the cost. A cable whose
 * last transfer ran at the fast rate keeps the short horizon while silent: the
 * first CLOCK after idle can land a whole idle horizon late, eight fast
 * transfers, and only the rare game that uses that rate pays for it. */
#define LINK_HORIZON_IN_USE ((uint64_t)64)
#define LINK_HORIZON_IDLE ((uint64_t)2048)

/* How long after its last CLOCK, either way, the cable still counts as in
 * use: an eighth of a second. A protocol clocks a byte every few
 * milliseconds, or one a frame as Tetris does. */
#define LINK_IN_USE_HOLD ((uint64_t)1048576)

/* gb-sio messages (RetroArch's libretro-common/link/PROTOCOLS.md), packed by
 * hand so that another core can speak them. */
enum
{
	LS_STATE = 1,
	LS_CLOCK
};

enum
{
	LS_FLAG_ARMED = 1,
	LS_FLAG_FAST = 2
};

#define LS_MSG_SIZE 8

LinkSerial::LinkSerial()
	: LinkPortBase(RETRO_LINK_PROTOCOL_GB_SIO, LINK_SERIAL_CLOCK_RATE, "Link cable")
	, doubleSpeed_(false)
	, atStart_(false)
	, checkable_(false)
	, horizon_(LINK_HORIZON_IDLE)
	, fastSeen_(false)
	, lastClock_(0)
	, clockSeen_(false)
	, peerSb_(0xFF)
	, peerArmed_(false)
	, lastSb_(0)
	, lastFlags_(0)
	, published_(false)
	, busyUntil_(0)
	, busy_(false)
	, clockReady_(false)
	, clockAt_(0)
	, clockSb_(0xFF)
	, clockFast_(false)
	, pendingCount_(0)
{
	memset(pending_, 0, sizeof(pending_));
}

LinkSerial::~LinkSerial()
{
	stop();
}

void LinkSerial::attached()
{
	fastSeen_ = false;
	clockSeen_ = false;
	lastClock_ = 0;
	pendingCount_ = 0;
	published_ = false;
	clockReady_ = false;
	busy_ = false;
}

void LinkSerial::detached()
{
	pendingCount_ = 0;
	clockReady_ = false;
	busy_ = false;
}

void LinkSerial::reset()
{
	/* The cycle counter starts again; the next chunk anchors on it. What
	 * this machine offered or was shifting went with its registers, so its
	 * STATE goes out again. */
	unanchor();
	published_ = false;
	busy_ = false;
}

uint64_t LinkSerial::transferTicks(bool fastCgb) const
{
	uint64_t ticks = fastCgb ? LINK_XFER_FAST : LINK_XFER_NORMAL;

	/* A transfer is a fixed number of CPU cycles, and a cycle is half as long
	 * in double speed, as on the hardware. */
	return doubleSpeed_ ? (ticks >> 1) : ticks;
}

/* A CLOCK went down the wire at `tick`, from either end. The horizon
 * shortens at once. */
void LinkSerial::clocked(uint64_t tick)
{
	lastClock_ = tick;
	clockSeen_ = true;
	horizon_ = LINK_HORIZON_IN_USE;
}

bool LinkSerial::inUse() const
{
	return clockSeen_ && now() - lastClock_ < LINK_IN_USE_HOLD;
}

void LinkSerial::settle()
{
	if (busy_ && now() >= busyUntil_)
	{
		busy_ = false;
		published_ = false;
	}
}

void LinkSerial::wire(uint64_t tick, unsigned char type, unsigned char sb, unsigned char flags)
{
	unsigned char msg[LS_MSG_SIZE];

	memset(msg, 0, sizeof(msg));
	msg[0] = type;
	msg[1] = (unsigned char)busIndex();
	msg[2] = sb;
	msg[3] = flags;
	broadcast(tick, msg, sizeof(msg));
}

void LinkSerial::publish(unsigned char sb, unsigned char sc)
{
	unsigned char flags = 0;
	unsigned char out;

	/* Nobody on the wire to tell. A game polling for a partner flips SC
	 * thousands of times a second; the STATE goes out once a peer joins
	 * (membership() clears published_). */
	if (peers() < 2)
	{
		published_ = false;
		return;
	}

	/* Armed: the guest has set the transfer bit and waits to be clocked. A
	 * machine in the middle of a transfer is not, though the bit is still
	 * set: what SB holds part way through belongs to nobody.
	 *
	 * The speed is not published. An original Game Boy reads SC bit 1 back
	 * as 1 whatever was written, so it would call every DMG fast. Speed
	 * belongs to the machine that clocks, and CLOCK carries it. */
	if ((sc & 0x80) && !busy_)
		flags |= LS_FLAG_ARMED;

	out = (flags & LS_FLAG_ARMED) ? sb : 0xFF;

	if (published_ && out == lastSb_ && flags == lastFlags_)
		return;

	lastSb_ = out;
	lastFlags_ = flags;
	published_ = true;

	/* Stamped a horizon ahead, at or past the promise this machine made. */
	wire(now() + horizon_, LS_STATE, out, flags);
}

void LinkSerial::queue(const Pending &msg)
{
	if (pendingCount_ >= PENDING_MAX)
	{
		/* A peer sends on change, and cannot change this often within a
		 * horizon. Dropped rather than acted on early, which would change
		 * what the guest reads. */
		gambatte_log(RETRO_LOG_WARN,
			"Link cable: inbox full, dropping a message the horizon should have made"
			" impossible\n");
		return;
	}
	pending_[pendingCount_++] = msg;
}

void LinkSerial::apply(const Pending &msg)
{
	switch (msg.type)
	{
	case LS_STATE:
		peerSb_ = msg.sb;
		peerArmed_ = (msg.flags & LS_FLAG_ARMED) != 0;
		break;
	case LS_CLOCK:
		clocked(msg.tick);
		clockReady_ = true;
		clockAt_ = msg.tick;
		clockSb_ = msg.sb;
		clockFast_ = (msg.flags & LS_FLAG_FAST) != 0;
		break;
	default:
		break;
	}
}

void LinkSerial::applyDue()
{
	while (pendingCount_ > 0 && pending_[0].tick <= now())
	{
		apply(pending_[0]);
		memmove(&pending_[0], &pending_[1], sizeof(Pending) * (pendingCount_ - 1));
		--pendingCount_;
	}
}

void LinkSerial::received(uint64_t tick, unsigned from, const unsigned char *data, size_t len)
{
	Pending msg;

	(void)from;

	if (len != LS_MSG_SIZE)
		return;

	msg.tick = tick;
	msg.type = data[0];
	msg.sb = data[2];
	msg.flags = data[3];
	queue(msg);
}

bool LinkSerial::carries(unsigned count)
{
	if (count <= 2)
		return true;

	gambatte_log(RETRO_LOG_WARN,
	             "Link cable: %u machines on one wire; a Game Boy link cable carries 2\n", count);
	return false;
}

void LinkSerial::membership()
{
	/* Forget the other end, and say everything again. What was on the wire
	 * before the change is no evidence about what is on it now, and a
	 * machine cabled in since has never heard this one's STATE. What was in
	 * flight belonged to the old cable. */
	peerSb_ = 0xFF;
	peerArmed_ = false;
	published_ = false;
	clockReady_ = false;
	pendingCount_ = 0;
}

void LinkSerial::ask(uint64_t tick, uint64_t frameEnd, uint64_t &safe, uint64_t &request)
{
	horizon_ = (inUse() || fastSeen_) ? LINK_HORIZON_IN_USE : LINK_HORIZON_IDLE;

	safe = promiseTo(tick + horizon_);

	/* Never past its own promise, nor the span's end. */
	request = tick + horizon_;
	if (request > frameEnd)
		request = frameEnd;
}

void LinkSerial::due()
{
	applyDue();
	settle();
}

/* The machine stops at a waiting message's landing tick and at the end of its
 * own transfer, so each is acted on as the next chunk starts. */
uint64_t LinkSerial::dueAt() const
{
	uint64_t at = RETRO_LINK_UNBOUNDED;

	if (pendingCount_ > 0)
		at = pending_[0].tick;
	if (busy_ && busyUntil_ < at)
		at = busyUntil_;
	return at;
}

void LinkSerial::running(uint64_t tick)
{
	LinkPortBase::running(tick);
	atStart_ = true;
	checkable_ = false;
}

void LinkSerial::stopped()
{
	LinkPortBase::stopped();
	atStart_ = false;
	checkable_ = false;
}

/* Not saved: doubleSpeed_, set by the first report of a chunk before it is
 * read; atStart_ and checkable_, which end with the chunk; horizon_, which
 * ask() sets at every advance. Slots past pendingCount_ are written as zeros,
 * so one state always saves the same bytes. */
void LinkSerial::saveState(LinkStateOut &out) const
{
	unsigned i;

	LinkPortBase::saveState(out);
	out.u8(fastSeen_);
	out.u64(lastClock_);
	out.u8(clockSeen_);
	out.u8(peerSb_);
	out.u8(peerArmed_);
	out.u8(lastSb_);
	out.u8(lastFlags_);
	out.u8(published_);
	out.u64(busyUntil_);
	out.u8(busy_);
	out.u8(clockReady_);
	out.u64(clockAt_);
	out.u8(clockSb_);
	out.u8(clockFast_);
	out.u8(pendingCount_);
	for (i = 0; i < PENDING_MAX; i++)
	{
		if (i < pendingCount_)
		{
			out.u64(pending_[i].tick);
			out.u8(pending_[i].type);
			out.u8(pending_[i].sb);
			out.u8(pending_[i].flags);
		}
		else
			out.zeros(8 + 3);
	}
}

void LinkSerial::loadState(LinkStateIn &in)
{
	unsigned i;

	LinkPortBase::loadState(in);
	fastSeen_ = in.u8() != 0;
	lastClock_ = in.u64();
	clockSeen_ = in.u8() != 0;
	peerSb_ = in.u8();
	peerArmed_ = in.u8() != 0;
	lastSb_ = in.u8();
	lastFlags_ = in.u8();
	published_ = in.u8() != 0;
	busyUntil_ = in.u64();
	busy_ = in.u8() != 0;
	clockReady_ = in.u8() != 0;
	clockAt_ = in.u64();
	clockSb_ = in.u8();
	clockFast_ = in.u8() != 0;
	pendingCount_ = in.u8();
	if (pendingCount_ > PENDING_MAX)
		pendingCount_ = PENDING_MAX;
	for (i = 0; i < PENDING_MAX; i++)
	{
		pending_[i].tick = in.u64();
		pending_[i].type = in.u8();
		pending_[i].sb = in.u8();
		pending_[i].flags = in.u8();
	}
	atStart_ = false;
	checkable_ = false;
}

void LinkSerial::forget()
{
	/* The registers are another state's: this side starts again as at a
	 * reset, and what the peer said was said to the machine that is gone. */
	reset();
	peerSb_ = 0xFF;
	peerArmed_ = false;
	clockReady_ = false;
	pendingCount_ = 0;
}

void LinkSerial::tick(unsigned long cc, bool doubleSpeed, unsigned char sb, unsigned char sc)
{
	if (!inChunk())
		return;

	/* What time brings, a message coming due or a transfer ending, is acted
	 * on as a chunk starts (due()), not here. */
	checkable_ = atStart_;
	atStart_ = false;
	doubleSpeed_ = doubleSpeed;
	note(cc, doubleSpeed);
	publish(sb, sc);
}

bool LinkSerial::check(unsigned char out, unsigned char &in, bool &fastCgb)
{
	/* `out` is the peer's to read, and it did, out of this machine's last
	 * STATE: on a cable the byte sits in the shift register before the
	 * clock arrives. */
	(void)out;

	if (!inChunk() || !checkable_)
		return false;
	checkable_ = false;

	if (peers() < 2 || !clockReady_ || now() < clockAt_)
		return false;

	clockReady_ = false;

	/* A CLOCK nobody answered within its transfer is dropped: taken later it
	 * would hand its byte to the transfer the game arms next, one out of
	 * step. */
	if (now() > clockAt_ + transferTicks(clockFast_))
		return false;

	in = clockSb_;
	fastCgb = clockFast_;
	fastSeen_ = clockFast_;

	busy_ = true;
	busyUntil_ = now() + transferTicks(clockFast_);
	published_ = false;
	publish(0xFF, 0);
	return true;
}

unsigned char LinkSerial::send(unsigned char data, bool fastCgb)
{
	if (!inChunk() || peers() < 2)
		return 0xFF;

	applyDue();
	fastSeen_ = fastCgb;
	clocked(now());

	/* Stamped a horizon out: the peer may have run up to this machine's
	 * promise and no further, so it has not passed this tick. Its half of the
	 * transfer starts that much after this one's. */
	wire(now() + horizon_, LS_CLOCK, data, fastCgb ? LS_FLAG_FAST : 0);

	busy_ = true;
	busyUntil_ = now() + transferTicks(fastCgb);
	published_ = false;
	publish(0xFF, 0);

	/* What the peer's register held as its last STATE landed. An unarmed
	 * peer reads as the 0xFF of an open line. */
	return peerArmed_ ? peerSb_ : 0xFF;
}
