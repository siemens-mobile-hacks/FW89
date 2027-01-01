/* SPDX-License-Identifier: MIT */
/* javad's internals (services/java): the output buffer, the frame buffer, the VM host, the
   MIDP natives' event queue and the daemon. */
#ifndef FW89_SERVICES_JAVA_INTERNAL_H
#define FW89_SERVICES_JAVA_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct bus;

/*
 * Runs the jar (its absolute path) on the calling thread until its main class returns,
 * System.exit() is called, or vm_stop() asks it to stop (checked after every time slice). main is
 * the main class; empty means a MIDlet suite (java/java.h). Returns the exit
   code, or a negative errno when the VM could not run it. The caller's stack must be large:
   at least JAVA_VM_STACK_BYTES.
 */
int vm_run(struct bus *bus, const char *path, const char *main);
/* Before the thread of a run is made: forgets the stop and the events of the run before. A stop or
   an exit request from here on is for the run to come, even before vm_run() is called. */
void vm_prepare(void);
/* Asks the running VM to stop. */
void vm_stop(void);
/* Whether the run's screen is in front (JAVA_REQ_SHOWN): it sets javad's CPU floor while a
   run goes on (D70). Any thread. */
void vm_shown(bool shown);
void vm_park_ticks(bool pause);
/* How long the last run took (vm_run fills it in). */
extern uint32_t vm_last_ms;
#define JAVA_VM_STACK_BYTES (256u * 1024u) /* the VM's native frames: C++ recursion */

/* Output buffer (java/java.h): the writer side. */
void java_output_write(const char *s, size_t n);
/* The run's microedition.platform is "SIE-<model>/<version>" from now on (vm.c). */
void java_siemens_platform(void);

/* Whether output arrived since the reader last looked, and the reader's clear. */
bool java_output_pending(void);
void java_output_clear_pending(void);
/* Publishes "output is waiting" on BUS_TOPIC_JAVA when output is pending. */
void java_output_notify(struct bus *bus);

/* MIDP (midp.c): the natives' event queue. An event is four ints: the type and three
   words of its own. */
struct midp_event {
	int type, a, b, c;
};
#define MIDP_EV_REPEAT 3 /* of a key that is held */
#define MIDP_EV_EXIT 4
/* The user sees the MIDlet (a: 1) or something covers it (0). No key: b is -1. */
#define MIDP_EV_FRONT 5
/* Queues an event for the MIDlet's event loop and wakes the VM's thread. Any thread. */
void midp_event_post(const struct midp_event *ev);
/* Whether no MIDP_EV_FRONT waits and the MIDlet's hideNotify() or showNotify() of the last one has
   returned. */
bool midp_front_heard(void);
/* Queues the host's exit request: the event loop ends the MIDlet. Any thread. */
void midp_exit_post(void);
/* Wakes the VM's thread (a stop request too). Any thread. */
void midp_wake(void);
/* Names the MIDlet suite (the jar's name without ".jar", and its path) for its record stores'
   directory and for what it may open (path_rule.h); both empty for a CLDC program, which gets none of the natives. Before the VM
   starts. */
void midp_set_suite(const char *name, const char *path);
/* True once an exit request was queued since the VM started. */
bool midp_exit_requested(void);
/* Drops the events of a finished run. */
void midp_events_clear(void);
/* Closes the files the run's MIDlet left open (after the VM ended). */
void midp_files_close(void);
/* Stops the MIDI track the run's MIDlet left playing (after the VM ended). */
void midp_midi_stop(void);
/* Pauses the run's track, for a VM that is paused: whether it was playing. Resume plays it on, if
   it is still audiod's and still paused. On the VM's thread. */
bool midp_midi_pause(void);
void midp_midi_resume(void);
void midp_vibra_stop(void);

/* The three calls below run on the VM's thread, from JVMSPI_CheckEvents: */
/* Unblocks the threads waiting in getEvent() whose event arrived or whose wait ended. */
void midp_events_check(const void *blocked_threads, int count);
/* Milliseconds until the nearest getEvent() wait ends, -1 when none does. */
long midp_next_deadline(void);
/* Waits for an event, a wake-up or ms milliseconds (ms < 0: until something happens). */
void midp_wait(long ms);

/* Publishes on BUS_TOPIC_JAVA from the VM's thread (the daemon's bus handle). */
struct bus *javad_bus(void);


#endif
