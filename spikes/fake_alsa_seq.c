// An ALSA sequencer that does nothing, to preload into Qtractor where
// /dev/snd/seq isn't available. Enough for its windows and audio; no MIDI ports
// and no queue time, so it says nothing about MIDI.
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <unistd.h>

struct seq { int fd; };
int snd_seq_open(struct seq **s, char const *name, int streams, int mode)
{
  (void)name; (void)streams; (void)mode;
  *s = malloc(sizeof **s);
  (*s)->fd = eventfd(0, 0); // never readable
  return 0;
}
int snd_seq_close(struct seq *s) { close(s->fd); free(s); return 0; }
int snd_seq_client_id(struct seq *s) { (void)s; return 128; }
int snd_seq_poll_descriptors_count(struct seq *s, short e) { (void)s; (void)e; return 1; }
int snd_seq_poll_descriptors(struct seq *s, struct pollfd *p, unsigned n, short e)
{
  if(!n) return 0;
  p->fd = s->fd; p->events = e; p->revents = 0;
  return 1;
}
int snd_seq_event_input(struct seq *s, void **e) { (void)s; *e = 0; return -EAGAIN; }
#define RETURNS(name, value) int name(struct seq *s) { (void)s; return value; }
RETURNS(snd_seq_query_next_client, -ENOENT)
RETURNS(snd_seq_query_next_port, -ENOENT)
RETURNS(snd_seq_query_port_subscribers, -ENOENT)
RETURNS(snd_seq_get_any_client_info, -ENOENT)
RETURNS(snd_seq_get_any_port_info, -ENOENT)
RETURNS(snd_seq_get_queue_status, -ENOENT)
#define NOTHING(name) RETURNS(name, 0)
NOTHING(snd_seq_set_client_name) NOTHING(snd_seq_alloc_queue) NOTHING(snd_seq_free_queue)
NOTHING(snd_seq_control_queue) NOTHING(snd_seq_create_simple_port) NOTHING(snd_seq_delete_simple_port)
NOTHING(snd_seq_drain_output) NOTHING(snd_seq_drop_input) NOTHING(snd_seq_drop_output)
NOTHING(snd_seq_event_input_pending) NOTHING(snd_seq_event_output) NOTHING(snd_seq_event_output_direct)
NOTHING(snd_seq_get_port_info) NOTHING(snd_seq_set_port_info) NOTHING(snd_seq_get_queue_tempo)
NOTHING(snd_seq_set_queue_tempo) NOTHING(snd_seq_set_queue_timer) NOTHING(snd_seq_remove_events)
NOTHING(snd_seq_subscribe_port) NOTHING(snd_seq_unsubscribe_port) NOTHING(snd_seq_free_event)
