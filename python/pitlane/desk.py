"""Out-of-process Python strategy attached to the pitlane desk.

The :class:`Bridge` in :mod:`pitlane.strategy` only works when Python shares the
engine process. This module attaches the same memory-mapped desk the trading
roles use, so a Python strategy can run as its own OS process:

* quotes arrive on the quote ring,
* execution reports arrive on the strategy report mirror,
* orders leave as intents and still pass the engine's risk and OMS.

Quick start::

    import pitlane

    class Dip(pitlane.DeskStrategy):
        def on_quote(self, q):
            if q.bid_px and q.ask_px:
                self.ctx.insert(1, 1, (q.bid_px + q.ask_px) // 2, 1)

    with pitlane.Desk.open("run/desk.bin") as desk:
        pitlane.desk_run(Dip(desk), desk)

The engine must run with ``strategy = remote`` (or ``local_roles = engine strat``
in a cluster) so it drains intents and mirrors reports to this process.
"""

from __future__ import annotations

import ctypes
import time

from . import _load

__all__ = ["Desk", "DeskContext", "DeskStrategy", "Intent", "Quote", "Report", "desk_run"]

SIDE_BUY = 1
SIDE_SELL = 2
ACT_ENTER = 1
ACT_PULL = 2
STYLE_DAY = 1
STYLE_PASSIVE = 2
STYLE_IMMEDIATE = 3
STYLE_ALL = 4
STYLE_BEST_FIVE = 5
SRC_MANUAL = 0
SRC_AUTO = 1


class _PlIntent(ctypes.Structure):
    _fields_ = [
        ("tag", ctypes.c_uint64),
        ("name", ctypes.c_uint32),
        ("acct", ctypes.c_uint32),
        ("px", ctypes.c_int64),
        ("qty", ctypes.c_int64),
        ("stamp_us", ctypes.c_int64),
        ("side", ctypes.c_uint8),
        ("act", ctypes.c_uint8),
        ("style", ctypes.c_uint8),
        ("off", ctypes.c_int8),
        ("lot", ctypes.c_int32),
        ("hedge", ctypes.c_uint8),
        ("biz", ctypes.c_uint8),
        ("px_mode", ctypes.c_uint8),
        ("force_reason", ctypes.c_uint8),
        ("src", ctypes.c_uint8),
        ("pad", ctypes.c_uint8 * 3),
    ]


class _PlQuote(ctypes.Structure):
    _fields_ = [
        ("name", ctypes.c_uint32),
        ("phase", ctypes.c_uint8),
        ("pad", ctypes.c_uint8 * 3),
        ("exch_us", ctypes.c_int64),
        ("local_us", ctypes.c_int64),
        ("bid_px", ctypes.c_int64),
        ("ask_px", ctypes.c_int64),
        ("last_px", ctypes.c_int64),
        ("bid_qty", ctypes.c_int64),
        ("ask_qty", ctypes.c_int64),
        ("last_qty", ctypes.c_int64),
    ]


class _PlReport(ctypes.Structure):
    _fields_ = [
        ("tag", ctypes.c_uint64),
        ("contra", ctypes.c_uint64),
        ("px", ctypes.c_int64),
        ("qty", ctypes.c_int64),
        ("left", ctypes.c_int64),
        ("stamp_us", ctypes.c_int64),
        ("why", ctypes.c_uint16),
        ("phase", ctypes.c_uint8),
        ("side", ctypes.c_uint8),
        ("cause", ctypes.c_uint8),
        ("biz", ctypes.c_uint8),
        ("pad", ctypes.c_uint8 * 2),
        ("name", ctypes.c_uint32),
    ]


class Intent:
    """One order intent, decoded from the C record."""

    __slots__ = tuple(name for name, _ in _PlIntent._fields_ if name != "pad")

    def __init__(self, **kwargs):
        for name in self.__slots__:
            setattr(self, name, int(kwargs.get(name, 0)))

    def as_raw(self):
        raw = _PlIntent()
        for name in self.__slots__:
            setattr(raw, name, getattr(self, name))
        return raw

    def __repr__(self):
        return "Intent(tag=%d, name=%d, side=%d, px=%d, qty=%d)" % (
            self.tag, self.name, self.side, self.px, self.qty)


class Quote:
    """One top-of-book quote."""

    __slots__ = tuple(name for name, _ in _PlQuote._fields_ if name != "pad")

    def __init__(self, raw):
        for name in self.__slots__:
            setattr(self, name, getattr(raw, name))

    def __repr__(self):
        return "Quote(name=%d, bid=%d, ask=%d, last=%d)" % (
            self.name, self.bid_px, self.ask_px, self.last_px)


class Report:
    """One execution report; phase 2 working, 3 partial, 5 filled, 6 cancelled, 7 denied."""

    __slots__ = tuple(name for name, _ in _PlReport._fields_ if name != "pad")

    def __init__(self, raw):
        for name in self.__slots__:
            setattr(self, name, getattr(raw, name))

    def __repr__(self):
        return "Report(tag=%d, name=%d, phase=%d, px=%d, qty=%d)" % (
            self.tag, self.name, self.phase, self.px, self.qty)


class DeskContext:
    """Order entry handed to a :class:`DeskStrategy`."""

    __slots__ = ("desk", "acct", "src")

    def __init__(self, desk, acct=1, src=SRC_AUTO):
        self.desk = desk
        self.acct = acct
        self.src = src

    def insert(self, name, side, px, qty, tag=0, style=STYLE_IMMEDIATE, off=0):
        return self.desk.insert(name, side, px, qty, acct=self.acct, tag=tag,
                                style=style, off=off, src=self.src)

    def cancel(self, tag, name=0):
        return self.desk.cancel(tag, name, acct=self.acct, src=self.src)


class Desk:
    """A process-local attachment to one desk mapping."""

    def __init__(self, handle):
        self._h = handle

    @classmethod
    def open(cls, path, seat=0):
        lib = _bind(_load())
        handle = lib.pl_desk_open_seat(str(path).encode("utf-8"), int(seat))
        if not handle:
            raise OSError("cannot attach desk: %s (seat %d)" % (path, int(seat)))
        return cls(handle)

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()
        return False

    def __del__(self):
        try:
            self.close()
        except Exception:
            pass

    def close(self):
        if self._h:
            _load().pl_desk_close(self._h)
            self._h = None

    def _handle(self):
        if not self._h:
            raise RuntimeError("desk is closed")
        return self._h

    def insert(self, name, side, px, qty, acct=1, tag=0, style=STYLE_IMMEDIATE, off=0,
               hedge=0, biz=0, src=SRC_AUTO):
        raw = Intent(tag=tag, name=name, acct=acct, px=px, qty=qty, side=side,
                     act=ACT_ENTER, style=style, off=off, hedge=hedge, biz=biz, src=src).as_raw()
        return bool(_load().pl_desk_send(self._handle(), ctypes.byref(raw)))

    def cancel(self, tag, name=0, acct=1, src=SRC_AUTO):
        raw = Intent(tag=tag, name=name, acct=acct, px=0, qty=0, side=0,
                     act=ACT_PULL, style=STYLE_IMMEDIATE, src=src).as_raw()
        return bool(_load().pl_desk_send(self._handle(), ctypes.byref(raw)))

    def poll_quote(self):
        raw = _PlQuote()
        if not _load().pl_desk_poll_quote(self._handle(), ctypes.byref(raw)):
            return None
        return Quote(raw)

    def poll_report(self):
        raw = _PlReport()
        if not _load().pl_desk_poll_report(self._handle(), ctypes.byref(raw)):
            return None
        return Report(raw)


class DeskStrategy:
    """Subclass and override the handlers you need."""

    def __init__(self, desk, acct=1, src=SRC_AUTO):
        self.desk = desk
        self.ctx = DeskContext(desk, acct, src)
        self.stopped = False

    def stop(self):
        self.stopped = True

    def on_start(self):
        pass

    def on_stop(self):
        pass

    def on_quote(self, quote):
        pass

    def on_report(self, report):
        pass


def desk_run(strategy, desk=None, idle_sleep=0.0002):
    """Pump quotes and reports until :meth:`DeskStrategy.stop` or Ctrl-C."""
    desk = desk or strategy.desk
    strategy.on_start()
    handled = 0
    try:
        while not strategy.stopped:
            moved = 0
            while True:
                quote = desk.poll_quote()
                if quote is None:
                    break
                strategy.on_quote(quote)
                moved += 1
                handled += 1
            while True:
                report = desk.poll_report()
                if report is None:
                    break
                strategy.on_report(report)
                moved += 1
                handled += 1
            if moved == 0 and idle_sleep:
                time.sleep(idle_sleep)
    except KeyboardInterrupt:
        pass
    finally:
        strategy.on_stop()
    return handled


def _bind(lib):
    if getattr(lib, "_pitlane_desk_bound", False):
        return lib
    lib.pl_desk_open.argtypes = [ctypes.c_char_p]
    lib.pl_desk_open.restype = ctypes.c_void_p
    lib.pl_desk_open_seat.argtypes = [ctypes.c_char_p, ctypes.c_uint32]
    lib.pl_desk_open_seat.restype = ctypes.c_void_p
    lib.pl_desk_close.argtypes = [ctypes.c_void_p]
    lib.pl_desk_close.restype = None
    lib.pl_desk_send.argtypes = [ctypes.c_void_p, ctypes.POINTER(_PlIntent)]
    lib.pl_desk_send.restype = ctypes.c_int
    lib.pl_desk_poll_quote.argtypes = [ctypes.c_void_p, ctypes.POINTER(_PlQuote)]
    lib.pl_desk_poll_quote.restype = ctypes.c_int
    lib.pl_desk_poll_report.argtypes = [ctypes.c_void_p, ctypes.POINTER(_PlReport)]
    lib.pl_desk_poll_report.restype = ctypes.c_int
    lib._pitlane_desk_bound = True
    return lib
