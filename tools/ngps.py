#!/usr/bin/env python3
"""ngps: list the processes and threads of a phone running in ngage-emu,
Symbian's or Linux's, as the Tasks tab of ngage-emu-gui does. It only looks.

    ngage-emu run --monitor
    py ngps.py [--port 2347]

It asks the monitor for "tasks" (src/frontend/monitor.h) twice, a second
apart, for the CPU time in between. One program at a time can use the
monitor, so not while ngage-emu-gui is connected.
"""
import argparse
import socket
import sys
import time

STATES = {1: "suspended", 2: "waiting", 3: "mutex", 4: "ready", 5: "running", 6: "dead"}


def tasks(answers):
    """One answer: cycles counted, bytes shared, whether there are more, and
    the tasks, each a list of its fields."""
    answer = answers.readline().decode("ascii").rstrip("\n")
    if not answer.startswith("ok tasks "):
        raise ValueError(answer or "no answer; is another program using the monitor?")
    more, cycles, shared, *rest = answer[len("ok tasks "):].split(" ", 3)
    if rest and rest[0].startswith("os="):  # Linux
        rest = rest[0].split(" ", 1)[1:]
    found = [t.split(",", 3 if t.startswith("p,") else 8) for t in rest[0].split("|")] if rest else []
    return int(cycles[7:]), int(shared[7:]), more == "more=1", found


def ask(port, seconds):
    with socket.create_connection(("127.0.0.1", port), timeout=10) as s, s.makefile("rb") as answers:
        s.sendall(b"NGMON 1\ntasks\n")
        answers.readline()
        before = tasks(answers)
        time.sleep(seconds)
        s.sendall(b"tasks\n")
        return before, tasks(answers)


def kb(size):
    return "%d KB" % (int(size) // 1024) if int(size) >= 0 else "-"


def show(before, after):
    cycles, shared, more, found = after
    if not found:
        raise ValueError("no tasks: the kernel is not up yet, or this firmware keeps them elsewhere")
    old = {t[1]: int(t[6]) for t in before[3] if t[0] == "t"}
    grown = cycles - before[0]
    share, process = {}, None
    for t in found:
        if t[0] == "p":
            process = ("p", t[1])
            share[process] = 0.0
        elif grown > 0:
            share["t", t[1]] = 100.0 * max(int(t[6]) - old.get(t[1], 0), 0) / grown
            share[process] += share["t", t[1]]
    print("%4s  %-42s%-10s %8s %7s %9s %9s %9s" % (
        "id", "process / thread", "state", "priority", "CPU %", "memory", "stack", "heap"))
    total = shared
    for t in found:
        cpu = "%.1f" % share[t[0], t[1]] if grown > 0 else "-"
        if t[0] == "p":
            print("%4s  %-61s %7s %9s" % (t[1], t[3], cpu, kb(t[2])))
            total += max(int(t[2]), 0)
            continue
        _, number, state, priority, stack, heap, _, _, name = t
        memory = int(stack) + max(int(heap), 0) if int(stack) >= 0 else -1
        print("%4s    %-40s%-10s %8s %7s %9s %9s %9s" % (
            number, name, STATES.get(int(state), "state " + state), priority, cpu, kb(memory), kb(stack), kb(heap)))
    processes = sum(t[0] == "p" for t in found)
    kernel = int(int(found[0][2]) < 0)  # Linux's own threads are no process
    print("%d processes, %d threads%s, %s%s" % (
        processes - kernel, len(found) - processes, " and more" if more else "", kb(total),
        "" if kernel else ", %s of them shared" % kb(shared)))


def main():
    ap = argparse.ArgumentParser(description="List the processes and threads of the running phone.")
    ap.add_argument("--port", type=int, default=2347, help="the emulator's --monitor port (2347)")
    ap.add_argument("--seconds", type=float, default=1.0, help="how long to measure CPU time (1)")
    args = ap.parse_args()
    try:
        show(*ask(args.port, args.seconds))
    except (OSError, ValueError) as e:
        sys.exit("ngps: %s" % e)


if __name__ == "__main__":
    main()
