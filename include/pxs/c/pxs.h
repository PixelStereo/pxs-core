/* pxs-core's C interface: what a program that is not C++ (a Flutter application through dart:ffi, a script, another language's runtime)
 * needs from pxs-core: the OSC codec, the address space (parameters, actions, signals, OSC applied to it, what an OSCQuery client is
 * told), presets, DMX frames, MIDI messages, the WebSocket handshake.
 *
 * Rules, the same for every function:
 *  - Nothing throws and nothing aborts: a failure is a status (a negative number or NULL, and `status` when there is one).
 *  - Nothing is thread safe: use one object from one thread at a time (an isolate's, a UI's); callbacks run on the thread that called.
 *  - A callback may free the object it was called from (a parameter's setter, an action: the tree; a host's: the runner): it is released
 *    when the call returns. It must not use it afterwards.
 *  - What a function returns that you own (a buffer, a string) is freed with pxs_free; an object with pxs_<name>_free. What you hand
 *    to a function is copied before it returns: it need not outlive the call. A pointer inside a result is valid until the object that
 *    holds it is freed, or the next call that changes it (said where it matters).
 *  - Text is UTF-8, NUL-terminated; sizes are in bytes.
 *  - The version of this interface is PXS_C_API_VERSION: it grows by adding, and changes only with a new major version.
 */
#ifndef PXS_C_PXS_H
#define PXS_C_PXS_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(PXS_C_SHARED)
#if defined(PXS_C_BUILDING)
#define PXS_API __declspec(dllexport)
#else
#define PXS_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define PXS_API __attribute__((visibility("default")))
#else
#define PXS_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PXS_C_API_VERSION 1

/* ---- general ------------------------------------------------------------------------------------------------------------------ */

typedef enum {
    PXS_OK = 0,
    PXS_ERR_ARGUMENT = -1,  /* a NULL, a size or a number that cannot be */
    PXS_ERR_MALFORMED = -2, /* a packet or a text that is not what it should be, or beyond a limit */
    PXS_ERR_NOT_FOUND = -3, /* no node at that address */
    PXS_ERR_REFUSED = -4,   /* the node does not take that (locked, read only, a value that does not fit) */
    PXS_ERR_INTERNAL = -5   /* an exception was caught at the boundary: a bug, say it */
} pxs_status;

PXS_API int pxs_api_version(void);      /* PXS_C_API_VERSION of the library that is loaded */
PXS_API const char *pxs_version(void);  /* pxs-core's version, "0.9.0" (a static string) */
PXS_API void pxs_free(void *p);         /* frees a buffer or a string this library returned; NULL is fine */

/* ---- values ------------------------------------------------------------------------------------------------------------------- */

typedef enum {
    PXS_NIL = 0, PXS_BOOL, PXS_INT32, PXS_INT64, PXS_FLOAT, PXS_DOUBLE, PXS_STRING, PXS_VEC2, PXS_VEC3, PXS_VEC4, PXS_BLOB
} pxs_kind;

/* A value of the address space. Which members mean something depends on `kind`: BOOL boolean; INT32 and INT64 integer; FLOAT and DOUBLE
 * number; VEC2/3/4 vec[0..n-1]; STRING and BLOB data and size (a string's size does not count its NUL). A value you give is read
 * during the call; a value you get points into what holds it. */
typedef struct pxs_value {
    int32_t kind;
    int32_t boolean;
    int64_t integer;
    double number;
    float vec[4];
    const uint8_t *data;
    size_t size;
} pxs_value;

/* ---- OSC ---------------------------------------------------------------------------------------------------------------------- */

typedef struct pxs_osc_packet pxs_osc_packet; /* the messages of one decoded packet (a message, or a bundle flattened) */

/* NULL, and `*status` (when not NULL) says why, for a malformed, empty or oversized packet. */
PXS_API pxs_osc_packet *pxs_osc_decode(const uint8_t *data, size_t size, int *status);
PXS_API void pxs_osc_packet_free(pxs_osc_packet *packet);
PXS_API size_t pxs_osc_packet_count(const pxs_osc_packet *packet);
/* i-th message: its address and type tags (without the leading ',') are valid until the packet is freed; NULL when i is out of range. */
PXS_API const char *pxs_osc_message_address(const pxs_osc_packet *packet, size_t i);
PXS_API const char *pxs_osc_message_types(const pxs_osc_packet *packet, size_t i);
PXS_API size_t pxs_osc_message_argc(const pxs_osc_packet *packet, size_t i);
/* The k-th argument of the i-th message as a value (a number tag is INT32/INT64/FLOAT/DOUBLE, T and F BOOL, s S STRING, b BLOB,
 * N I and the rest NIL; c r m are INT64). PXS_OK, or PXS_ERR_ARGUMENT. */
PXS_API int pxs_osc_message_arg(const pxs_osc_packet *packet, size_t i, size_t k, pxs_value *out);

/* A message to encode: its address, its type tags (without the leading ','), one value per tag, in order. Each value is written as its
 * tag says (an 'i' takes a number and rounds it, an 'f' a float…); a missing one is the tag's zero. */
PXS_API int pxs_osc_encode(const char *address, const char *types, const pxs_value *args, size_t argc, uint8_t **out, size_t *size);

/* ---- the address space -------------------------------------------------------------------------------------------------------- */

typedef struct pxs_tree pxs_tree;

PXS_API pxs_tree *pxs_tree_new(void);
PXS_API void pxs_tree_free(pxs_tree *tree);

typedef enum { PXS_PARAM_FLOAT = 0, PXS_PARAM_INT, PXS_PARAM_BOOL, PXS_PARAM_CHOICE, PXS_PARAM_TEXT, PXS_PARAM_TRIGGER } pxs_param_type;

/* Where a parameter's value lives: `get` fills `*out` (a string it points to must stay valid until the next call of `get` or `set` on
 * the same parameter) and returns 0; `set` takes the value written (already held within the parameter's limits) and returns 0. */
typedef int (*pxs_get_fn)(void *user, pxs_value *out);
typedef int (*pxs_set_fn)(void *user, const pxs_value *in);
/* An action: the values it got, one per argument; returns 0 when it did it. */
typedef int (*pxs_action_fn)(void *user, const pxs_value *args, size_t argc);
/* Everything the tree says (the feedback of a parameter, a signal fired): an OSC packet, to send. */
typedef void (*pxs_output_fn)(void *user, const uint8_t *packet, size_t size);

/* A parameter at `path` ("/layer/1/opacity"). FLOAT and INT take min and max (the range shown and the limits); CHOICE takes its
 * keys (lower case) in `choices`; the others ignore both. `get` and `set` may be NULL for a parameter that is only written or only read. */
PXS_API int pxs_tree_add_parameter(pxs_tree *tree, const char *path, const char *label, int type, double min, double max, const char *const *choices,
                                   size_t choice_count, pxs_get_fn get, pxs_set_fn set, void *user);
/* A node declared by hand, of any arguments: a point ("ff"), a colour ("fff"), a text with its keys, with a range per argument, a default, and the
 * way to read and write its values. `get` fills up to `capacity` values and says how many in `*count` (a string a value points to stays valid
 * until the next call of `get` or `set` of this node); `set` takes the values written (one per argument) and returns 0 when it took them. A
 * node with a value may hold other nodes (add them at their own paths). Every address declared (a node, a parameter, an action, a signal) is
 * absolute and has a name: the root cannot be declared. PXS_ERR_ARGUMENT for one that is not, and for an `access` other than 0 to 3. */
typedef int (*pxs_values_get_fn)(void *user, pxs_value *out, size_t capacity, size_t *count);
typedef int (*pxs_values_set_fn)(void *user, const pxs_value *in, size_t count);
typedef struct pxs_node {
    const char *path;         /* "/kadran/controls/1/pad" */
    const char *types;        /* OSC type tags: "f", "ff", "fff", "s", "T"… */
    int32_t access;           /* 1 read, 2 write, 3 both */
    const char *description;  /* may be NULL */
    const char *unit;         /* OSCQuery UNIT of every argument ("distance.m"), or NULL */
    const double *min;        /* the range of each argument: `range_count` entries (one per argument); NULL: none */
    const double *max;
    size_t range_count;
    const char *const *vals;  /* the keys a text node takes (RANGE VALS), or NULL */
    size_t vals_count;
    const pxs_value *defaults; /* DEFAULT_VALUE, one per argument, or NULL: a reset writes these */
    size_t defaults_count;
    pxs_values_get_fn get;    /* NULL: not readable */
    pxs_values_set_fn set;    /* NULL: not writable */
    void *user;
} pxs_node;
PXS_API int pxs_tree_add_node(pxs_tree *tree, const pxs_node *node);
/* An action at `path` ("N": no argument), or a signal the application emits. `types` are OSC type tags. */
PXS_API int pxs_tree_add_action(pxs_tree *tree, const char *path, const char *types, pxs_action_fn action, void *user);
PXS_API int pxs_tree_add_signal(pxs_tree *tree, const char *path, const char *types);
PXS_API int pxs_tree_remove(pxs_tree *tree, const char *path); /* PXS_OK or PXS_ERR_NOT_FOUND */

PXS_API void pxs_tree_set_output(pxs_tree *tree, pxs_output_fn output, void *user); /* NULL: nothing is told */
/* Applies the messages of an OSC packet from the network; returns how many nodes took one, or a negative status.
 * The output is not told of what was written so: an application with several clients sends the values its setters took to the others. */
PXS_API int pxs_tree_apply_packet(pxs_tree *tree, const uint8_t *data, size_t size);
/* Says that a parameter now holds another value (its message goes to the output), or fires a signal with these values. */
PXS_API int pxs_tree_changed(pxs_tree *tree, const char *path);
PXS_API int pxs_tree_fire(pxs_tree *tree, const char *path, const pxs_value *args, size_t argc);
PXS_API int pxs_tree_lock(pxs_tree *tree, const char *path, int locked);

/* What an OSCQuery server answers to a request line (`method` "GET", `target` "/layer/1?VALUE"): the JSON body is returned (free it with
 * pxs_free; NULL when there is none) and `*status` is the HTTP status (200, 204, 400, 404, 405). `name` and `osc_port` are what HOST_INFO says. */
PXS_API char *pxs_oscquery_answer(const pxs_tree *tree, const char *name, int osc_port, const char *method, const char *target, int *status);
/* Whether a WebSocket asked for with this Origin header may be opened (answer 403 otherwise): 1 without one (NULL or "", a native client), for a
 * page of this machine (localhost, a loopback address) or of one of its `own` addresses, as text; 0 for any other page, a rebound name included. */
PXS_API int pxs_oscquery_origin_allowed(const char *origin, const char *const *own, size_t count);

/* Presets: the values of every parameter that is saved, as JSON text (free it); and put back from such a text. Returns the number of values
 * written, or a negative status. */
PXS_API char *pxs_preset_capture(const pxs_tree *tree, const char *name);
PXS_API int pxs_preset_recall(pxs_tree *tree, const char *json);

/* ---- the other side: a device's tree, as a client reads it -------------------------------------------------------------------- */

/* What an OSCQuery device answers to GET /, kept as a tree to browse and read. The sockets are the caller's (HTTP, WebSocket LISTEN, UDP): this
 * says what the answer and the values mean, with the same rule as the server's: a node with a TYPE or an ACCESS has a value, whether it holds
 * other nodes or not; one with neither is only a container. A reset is writing the node's DEFAULT_VALUE. */
typedef struct pxs_remote pxs_remote;

PXS_API pxs_remote *pxs_remote_new(void);
PXS_API void pxs_remote_free(pxs_remote *remote);
/* Replaces everything with an answer to GET / (JSON text). PXS_OK, or PXS_ERR_MALFORMED when it is not a node. */
PXS_API int pxs_remote_load(pxs_remote *remote, const char *json);
/* Forgets everything (the device went away). */
PXS_API void pxs_remote_clear(pxs_remote *remote);
/* A value the device told (LISTEN, ?VALUE): `value_json` is the JSON array, one entry per argument. PXS_OK, PXS_ERR_NOT_FOUND or PXS_ERR_MALFORMED. */
PXS_API int pxs_remote_set_value(pxs_remote *remote, const char *path, const char *value_json);
/* The OSC packet that writes `values_json` (a JSON array, one entry per argument) to a node: each argument as the node's type tags say, none for a
 * momentary action. The bytes are the library's (pxs_free). PXS_OK; PXS_ERR_NOT_FOUND; PXS_ERR_MALFORMED: not an array; PXS_ERR_REFUSED: the node
 * is not written, or takes another number of values. The tree is not changed: once sent, pxs_remote_set_value says what the node holds. */
PXS_API int pxs_remote_write(const pxs_remote *remote, const char *path, const char *values_json, uint8_t **out, size_t *size);
/* The same for a device that has no tree to read: the address and its OSC type tags are given. */
PXS_API int pxs_oscquery_write(const char *path, const char *type, const char *values_json, uint8_t **out, size_t *size);
/* One node as JSON (free it): path, name, type (OSC type tags), access, kind ("action", "signal" or ""), description, hasValue, container,
 * children (their names), value and default (arrays), and for a node of one argument "param": type (float, int, bool, choice, text, trigger),
 * label, access, min, max, lo, hi, step, unbounded, signal, action, unit, extendedType, choices, default. NULL when there is no such node. */
PXS_API char *pxs_remote_node(const pxs_remote *remote, const char *path);
/* What the tree is made of, not its values (free it): two trees with the same signature show the same. */
PXS_API char *pxs_remote_signature(const pxs_remote *remote);
/* The addresses of every node that has a value, in order, as a JSON array (free it). */
PXS_API char *pxs_remote_leaves(const pxs_remote *remote);

/* ---- DMX over the network (Art-Net, sACN) ------------------------------------------------------------------------------------- */

typedef struct pxs_dmx_frame {
    int32_t sacn;        /* 1: sACN, 0: Art-Net */
    int32_t universe;
    int32_t priority;    /* sACN */
    int32_t sequence;
    int32_t length;      /* channels in the packet (1..512) */
    int32_t terminated;  /* sACN */
    uint8_t cid[16];     /* sACN: the sender's id */
    char name[64];       /* sACN: the source's name, NUL-terminated */
    uint8_t values[512]; /* the levels */
} pxs_dmx_frame;

/* The packet of a frame (free it); PXS_ERR_ARGUMENT when the universe or the priority is out of range. */
PXS_API int pxs_dmx_encode(const pxs_dmx_frame *frame, uint8_t **out, size_t *size);
/* `sacn` says which protocol to expect. PXS_ERR_MALFORMED for anything that is not DMX of that protocol. The levels of an sACN source
   that synchronizes its universes are given as any other: this interface does not say what they wait for. */
PXS_API int pxs_dmx_decode(const uint8_t *data, size_t size, int sacn, pxs_dmx_frame *frame);

/* ---- MIDI channel messages ---------------------------------------------------------------------------------------------------- */

typedef struct pxs_midi_message {
    int32_t kind;    /* 0 control change, 1 note, 2 pitch bend, 3 program change */
    int32_t channel; /* 1..16 */
    int32_t number;  /* the controller, the note, the program */
    double value;    /* 0..1 (a note off is 0) */
} pxs_midi_message;

PXS_API int pxs_midi_parse(const uint8_t *data, size_t size, pxs_midi_message *out); /* PXS_OK, or PXS_ERR_MALFORMED (not a channel message we read) */
/* The bytes of a message: `kind` 0 control change, 1 note on, 2 note off, 3 pitch bend, 4 program change. Free the buffer. */
PXS_API int pxs_midi_build(int kind, int channel, int number, double value, uint8_t **out, size_t *size);

/* ---- filters ------------------------------------------------------------------------------------------------------------------ */

/* The filters of a value, as pxs/core/filter/filter.h has them: a kind is a number from 0 to pxs_filter_count() - 1, saved by its key
 * ("average", "damper", "return"…). Names, keys and descriptions are static strings. */
PXS_API int pxs_filter_count(void);
PXS_API const char *pxs_filter_key(int kind);   /* NULL for a kind out of range */
PXS_API const char *pxs_filter_name(int kind);  /* "Weighted Average"… */
PXS_API const char *pxs_filter_group(int kind); /* "Smoothing", "Shape", "Timing" or "Trigger" */
PXS_API const char *pxs_filter_about(int kind); /* what it does, in a sentence */
PXS_API int pxs_filter_from_key(const char *key); /* the kind, or PXS_ERR_NOT_FOUND */

typedef struct pxs_filter_setting {
    const char *name;   /* static */
    const char *suffix; /* " s", " /s" or "" */
    double min, max, def;
} pxs_filter_setting;
/* Setting `which` (0..3: a, b, c, d) of a kind: PXS_OK, or PXS_ERR_NOT_FOUND when the kind does not use it. */
PXS_API int pxs_filter_setting_of(int kind, int which, pxs_filter_setting *out);

/* A Math filter's operation: 0..pxs_math_op_count() - 1, saved by its key ("add", "one_minus"…) */
PXS_API int pxs_math_op_count(void);
PXS_API const char *pxs_math_op_key(int op);
PXS_API const char *pxs_math_op_name(int op); /* "x + a"… */
PXS_API int pxs_math_op_from_key(const char *key); /* the op, or PXS_ERR_NOT_FOUND */
PXS_API int pxs_math_op_uses_value(int op);         /* 1: it takes `a` */
PXS_API double pxs_math_op_apply(int op, double x, double a);

/* A key of a Curve filter: (t, v) in 0..1, eased towards the next one (curve: 0 to 5, 6 a Bézier by the handles, 100 a hold). */
typedef struct pxs_curve_key {
    double t, v;
    int32_t curve;
    double in_dt, in_dv, out_dt, out_dv; /* the Bézier handles; 0, 0: automatic */
} pxs_curve_key;

/* The value of a curve at `position` (its keys sorted by time): 1 and `*out`, 0 for a curve without keys, or a status. What a Curve filter
 * makes of a value, and what its editor draws. */
PXS_API int pxs_curve_at(const pxs_curve_key *keys, size_t count, double position, double *out);

/* One stage of a chain, as the application keeps it */
typedef struct pxs_filter_stage {
    int32_t kind;
    int32_t enabled;
    double a, b, c, d;           /* its settings */
    int32_t op;                  /* Math */
    const pxs_curve_key *curve;  /* Curve: its keys (NULL or none: the value goes through) */
    size_t curve_count;
} pxs_filter_stage;

typedef struct pxs_filter_chain pxs_filter_chain; /* the state of a value through its stages, frame after frame */

PXS_API pxs_filter_chain *pxs_filter_chain_new(void);
PXS_API void pxs_filter_chain_free(pxs_filter_chain *chain);
PXS_API void pxs_filter_chain_reset(pxs_filter_chain *chain);
/* A value from the source (not a number: ignored). */
PXS_API void pxs_filter_chain_input(pxs_filter_chain *chain, double value);
/* One frame of `dt` seconds through `stages` (read during the call). 1 and `*out` the result, 0 when nothing came in yet, or a status. */
PXS_API int pxs_filter_chain_step(pxs_filter_chain *chain, const pxs_filter_stage *stages, size_t count, double dt, double *out);
/* The value after each stage of the last step (`*count` of them), valid until the next step. */
PXS_API const double *pxs_filter_chain_stage_outputs(const pxs_filter_chain *chain, size_t *count);
/* 1 and `*out`, or 0: the source's last value; what entered the first Curve in the last step. */
PXS_API int pxs_filter_chain_level(const pxs_filter_chain *chain, double *out);
PXS_API int pxs_filter_chain_curve_input(const pxs_filter_chain *chain, double *out);

/* ---- interactions ------------------------------------------------------------------------------------------------------------- */

/* A value driven from outside (a key, MIDI, OSC, the sound) or by another value of the application, through shared filters, then to one
 * target or (the graph) to several: pxs/core/interaction/runner.h. The interactions, their groups and the graph are JSON, the format of
 * a project file ({"interactions": […], "interaction_groups": […], "interaction_graph": {…}}). The application answers a host: what is
 * at an address of a holder (an id: a layer, a device…; 0 is its own), its value now, how a value is written there.
 *
 * The host's callbacks run only inside pxs_interactions_step, synchronously, on the thread that made it (and, as everywhere here, one
 * thread at a time per runner: the C++ Runner takes feed() from any thread, this interface does not promise it). What a callback asks of the runner while pxs_interactions_step runs (_set, _remove, _load,
 * _set_graph, _reset) is answered as usual (an invalid document or graph is refused at once) and made when the step ends, in the order it was
 * asked; what _save shows is still the list as it was. A callback that frees the runner does not free it under the call: it is released when that returns. */

/* What is at an address: `type` a pxs_param_type, `access` 1 read, 2 write, 3 both, its range and step, a CHOICE's keys (they need only
 * stay valid until the callback returns: they are copied), the colour (r, g, b, a: 0..3) or point (x, y: 0..1) it is a component of, -1. */
typedef struct pxs_interaction_info {
    int32_t type;
    int32_t access;
    double min, max, step;
    const char *const *choices;
    size_t choice_count;
    int32_t color_component;
    int32_t point_component;
} pxs_interaction_info;

/* 1 and `*out` filled (its fields set to 0 / NULL / -1 before the call), 0: nothing there */
typedef int (*pxs_interaction_info_fn)(void *user, uint64_t holder, const char *path, pxs_interaction_info *out);
/* 1 and its value now as a number (a number, a switch 0 / 1, a choice's index), 0: nothing there */
typedef int (*pxs_interaction_read_fn)(void *user, uint64_t holder, const char *path, double *out);
/* Writes a value: a DOUBLE (a number), a BOOL (a switch), a STRING (a choice's key); NIL fires an action. 1 when written. */
typedef int (*pxs_interaction_write_fn)(void *user, uint64_t holder, const char *path, const pxs_value *value);
typedef int (*pxs_interaction_holder_fn)(void *user, uint64_t holder);
typedef void (*pxs_interaction_written_fn)(void *user, uint64_t holder, const char *path);
typedef int (*pxs_interaction_output_fn)(void *user, const char *path, double value, int32_t action);
typedef int (*pxs_interaction_path_fn)(void *user, const char *path);
/* An Action's consequence that sets a value: 1 when the application did it (a ramp over `time` seconds, eased by `curve`), 0 for the default
 * (written at once) */
typedef int (*pxs_interaction_consequence_fn)(void *user, uint64_t holder, const char *path, double value, double time, int32_t curve,
                                              double source_value);
/* An Action's OSC message: "host:port", its address, its arguments as a JSON array ("$value" standing for the source's value) */
typedef void (*pxs_interaction_osc_fn)(void *user, const char *destination, const char *address, const char *arguments_json,
                                       double source_value);
typedef double (*pxs_interaction_band_fn)(void *user, int32_t input, double low_hz, double high_hz);
typedef double (*pxs_interaction_audio_fn)(void *user, int32_t input);
/* 1 and the four numbers of the ADSR control of that key (attack, decay, sustain, release), 0: none */
typedef int (*pxs_interaction_adsr_fn)(void *user, const char *key, double *attack_decay_sustain_release);
typedef void (*pxs_interaction_fired_fn)(void *user, uint64_t interaction, int32_t met);

/* The host. `size` is sizeof(pxs_interaction_host) as the caller knows it: the members it does not reach are taken as NULL, so that hooks
 * can be added at its end. `info`, `read` and `write` are needed; every other one may be NULL (the default: nothing, or written at once). An
 * Audio source's Hit (onsets) needs the flux of the sound, which this interface does not take yet: it gives 0. */
typedef struct pxs_interaction_host {
    size_t size;
    void *user;
    pxs_interaction_info_fn info;
    pxs_interaction_read_fn read;
    pxs_interaction_write_fn write;
    pxs_interaction_holder_fn writable;           /* 0: a holder not written now (a locked layer) */
    pxs_interaction_written_fn written;           /* an interaction wrote there (a fade on it lets go) */
    pxs_interaction_output_fn write_output;       /* 1: an output of the application's own at that path of holder 0 */
    pxs_interaction_path_fn rewrites_each_frame;  /* 1: that output is written each frame, even unchanged */
    pxs_interaction_consequence_fn run_consequence;
    pxs_interaction_osc_fn send_osc;
    pxs_interaction_band_fn audio_band;           /* input: 0 the program mix, 1 the live input */
    pxs_interaction_audio_fn audio_level;
    pxs_interaction_audio_fn audio_onset;
    pxs_interaction_adsr_fn adsr;
    pxs_interaction_fired_fn fired;               /* an Action's answer changed */
} pxs_interaction_host;

/* What came in from a source. `source`: 0 keyboard, 1 MIDI, 2 OSC, 3 internal, 4 audio, 5 device; `message` (MIDI): 0 CC, 1 note, 2 pitch bend,
 * 3 program. `address`, `port` may be NULL. `color_components`: 0 a scalar, 3 RGB, 4 RGBA in `color`. */
typedef struct pxs_interaction_event {
    int32_t source;
    const char *address;
    const char *port;
    int32_t channel, message, number, argument;
    double value;
    double color[4];
    int32_t color_components;
    uint64_t holder; /* Device id, 0 for other sources */
} pxs_interaction_event;

typedef struct pxs_interactions pxs_interactions;

/* A runner answered by `host` (copied); NULL when `info`, `read` or `write` is missing. */
PXS_API pxs_interactions *pxs_interactions_new(const pxs_interaction_host *host);
PXS_API void pxs_interactions_free(pxs_interactions *runner);
/* The whole document, all or nothing: PXS_OK, or PXS_ERR_MALFORMED (not one, past a limit, a graph that does not compile; `*error`, when
 * given, says why: free it). */
PXS_API int pxs_interactions_load(pxs_interactions *runner, const char *json, char **error);
PXS_API char *pxs_interactions_save(const pxs_interactions *runner); /* the document (free it) */
/* One interaction as JSON: replaces the one of its id, or is added (its id given, in `*id` when not NULL). PXS_OK or a status:
 * PXS_ERR_REFUSED when a document can hold no more of them. */
PXS_API int pxs_interactions_set(pxs_interactions *runner, const char *interaction_json, uint64_t *id);
PXS_API int pxs_interactions_remove(pxs_interactions *runner, uint64_t id); /* PXS_OK or PXS_ERR_NOT_FOUND */
/* The graph as JSON ({"version": 1, "nodes": […], "edges": […]}): PXS_OK, or PXS_ERR_MALFORMED and `*error` (free it). */
PXS_API int pxs_interactions_set_graph(pxs_interactions *runner, const char *graph_json, char **error);
/* A source's value (never calls the host); an Internal Action's control ("control/…"), each value as an event. */
PXS_API int pxs_interactions_feed(pxs_interactions *runner, const pxs_interaction_event *event);
PXS_API int pxs_interactions_feed_control(pxs_interactions *runner, const char *path, double value);
/* One frame of `dt` seconds: the chains step and their targets are written through the host. */
PXS_API int pxs_interactions_step(pxs_interactions *runner, double dt);
PXS_API int pxs_interactions_reset(pxs_interactions *runner); /* every chain starts again */
/* Learning: the distinct sources heard (`source` -1: any kind), taken once `settle_seconds` of steps have passed since the first, as a
 * JSON array of events ({"source", "address", "port", "channel", "message", "number", "argument", "value"}; free it). */
PXS_API int pxs_interactions_set_learning(pxs_interactions *runner, int32_t on, int32_t source);
PXS_API char *pxs_interactions_take_learned(pxs_interactions *runner, double settle_seconds);
/* The live numbers, as a JSON array sorted by id ({"id", "input", "output", "curve_input", "met", "stages": […], and with a Y input
 * "y_input", "y_output", "y_curve_input", "y_stages"}; free it). */
PXS_API char *pxs_interactions_levels(const pxs_interactions *runner);
/* 1 and a Mapping's last result (after its shared filters only, with `shared`), 0: none yet, or a status. */
PXS_API int pxs_interactions_output(const pxs_interactions *runner, uint64_t id, int32_t shared, double *out);
PXS_API int pxs_interactions_osc_claimed(const pxs_interactions *runner, const char *address); /* 1: an OSC source listens to it */
PXS_API int pxs_interactions_wants_midi(const pxs_interactions *runner);                       /* 1: a MIDI source, or learning */
PXS_API uint64_t pxs_interactions_dropped(const pxs_interactions *runner);                     /* events cut from a flood */

/* ---- physics ------------------------------------------------------------------------------------------------------------------ */

/* How a control's numbers move, as pxs/core/physics/physics.h has it: mode 0 none (where the hand is), 1 Interpolate, 2 Mass-Spring. */
typedef struct pxs_physics {
    int32_t mode;
    double friction, attraction, tension, wall, rate;
} pxs_physics;

PXS_API void pxs_physics_defaults(pxs_physics *out);
PXS_API void pxs_physics_clamp(pxs_physics *settings); /* each setting within its range, the mode one of the three */
/* The settings of a number that goes back to its default once let go of: a Mass-Spring without a tension gets one that brings it home */
PXS_API void pxs_physics_homing(pxs_physics *settings);
/* One step of `dt` seconds of `count` numbers, each in the 0..1 of its range: `pos` and `vel` are moved in place towards `target`. `held`:
 * the hand is on the control; `hand` (NULL: all of them) says which numbers it holds. Number i moves by each[i], by the last one when
 * there are fewer, held within its range as pxs_physics_clamp does. 1 while something still moves, 0 when all is still, or a status:
 * PXS_ERR_ARGUMENT, nothing moved, for a number or a `dt` that is not finite, or a negative `dt`. */
PXS_API int pxs_physics_step(double *pos, double *vel, const double *target, size_t count, int held, const uint8_t *hand,
                             const pxs_physics *each, size_t each_count, double dt);

/* ---- widgets ------------------------------------------------------------------------------------------------------------------ */

/* pxs-core::ui (include/pxs/ui) for a host that is not C++: a surface and the controls on it. PROVISIONAL: it may still change until
 * the Flutter host has been measured on a phone (docs/ui-integration.md). No callbacks: after an input call, read the events. */
typedef struct pxs_ui pxs_ui;

typedef enum {
    PXS_UI_KNOB = 0, PXS_UI_SLIDER, PXS_UI_FADER, PXS_UI_STEPPER, PXS_UI_READOUT, PXS_UI_METER, PXS_UI_GRAPH, PXS_UI_LED,
    PXS_UI_TOGGLE, PXS_UI_CHOICE_BUTTONS, PXS_UI_CHOICE_MENU, PXS_UI_PUSH_BUTTON, PXS_UI_TEXT_BOX, PXS_UI_XY_PAD, PXS_UI_POINTS_PAD,
    PXS_UI_MULTI_SLIDER, PXS_UI_ADSR, PXS_UI_CURVE, PXS_UI_COLOR_SWATCH, PXS_UI_COLOR_PICKER, PXS_UI_SECTION, PXS_UI_FADE_PROGRESS,
    PXS_UI_RANGE_SLIDER, PXS_UI_ANGLE, PXS_UI_JOG, PXS_UI_STEP_GRID, PXS_UI_PADS, PXS_UI_PIANO, PXS_UI_TAP_TEMPO, PXS_UI_HOLD_BUTTON,
    PXS_UI_GRADIENT
} pxs_ui_kind;

typedef enum {
    PXS_UI_VERTICAL = 0, /* fader, meter, range slider */
    PXS_UI_SLIM,         /* fader */
    PXS_UI_SHOW_VALUE,   /* fader */
    PXS_UI_TAP,          /* push button */
    PXS_UI_SPREAD,       /* knob */
    PXS_UI_VALUE_INSIDE, /* knob */
    PXS_UI_TRAVEL,       /* knob: pixels for the whole range */
    PXS_UI_TICKS,        /* slider */
    PXS_UI_ORIGIN,       /* slider: where the fill starts */
    PXS_UI_HORIZONTAL,   /* multi slider */
    PXS_UI_SECONDS,      /* envelope; hold button: how long before it acts */
    PXS_UI_FIELD,        /* text box: typed by the hand */
    PXS_UI_SPRING,       /* fader, pad: let go of, it goes back to its default */
    PXS_UI_ROUND,        /* pad: a disc */
    PXS_UI_DETENTS,      /* jog wheel: clicks of a turn */
    PXS_UI_ROWS,         /* step grid, pads */
    PXS_UI_COLUMNS,      /* step grid, pads */
    PXS_UI_PLAYHEAD,     /* step grid: the column that plays, -1: none */
    PXS_UI_SINGLE,       /* step grid: at most one a column */
    PXS_UI_FIRST_NOTE,   /* piano: the MIDI note of its first key */
    PXS_UI_KEYS,         /* piano: how many */
    PXS_UI_VELOCITY,     /* pads, piano: the level says where the key was struck */
    PXS_UI_MIN_SPAN,     /* range slider: its two numbers stay that far apart */
    PXS_UI_FOLLOW,       /* points pad: a ball in a hand is where it is set, not under the finger (a physics brings it there) */
    PXS_UI_INERTIA       /* pad with PXS_UI_SPRING: 0 at once, up to 1 it swings longer before it rests; needs pxs_ui_tick */
} pxs_ui_option;

typedef struct pxs_ui_range {
    double min, max, default_value, step, skew;
    int32_t decimals, whole;
    const char *suffix; /* may be NULL */
} pxs_ui_range;

typedef struct pxs_ui_key {
    double t, v;
    int32_t curve; /* towards the next key, as pxs/core/timeline has it */
    double in_dt, in_dv, out_dt, out_dv;
} pxs_ui_key;

/* Colours are 0xAARRGGBB */
typedef struct pxs_ui_theme {
    uint32_t window, base, button, light, midlight, dark, shadow, accent, secondary_accent, text, muted;
    double radius, caption, body;
} pxs_ui_theme;

typedef enum { PXS_UI_MOUSE = 0, PXS_UI_TOUCH = 1 } pxs_ui_device;
typedef enum { PXS_UI_FINE = 1, PXS_UI_ALT = 2 } pxs_ui_modifier;
typedef enum {
    PXS_UI_LEFT = 0, PXS_UI_RIGHT, PXS_UI_UP, PXS_UI_DOWN, PXS_UI_RESET, PXS_UI_ESCAPE, PXS_UI_ACTIVATE
} pxs_ui_key_code;
typedef enum {
    PXS_UI_EVENT_EDIT = 0, /* value: 0 begin, 1 update, 2 end, 3 cancel; index: the ball of a points pad, the key of pads and a piano */
    PXS_UI_EVENT_HAPTIC,   /* value: 0 tick, 1 bump */
    PXS_UI_EVENT_REQUEST,  /* value: 0 menu, 1 colour sheet, 2 text */
    PXS_UI_EVENT_TYPE,     /* a value was tapped: open the text entry on its text rect */
    PXS_UI_EVENT_TEXT,     /* what the hand wrote in a text box */
    PXS_UI_EVENT_BALL_UP   /* index: the ball a finger let go of */
} pxs_ui_event_kind;

typedef struct pxs_ui_event {
    int32_t kind;
    uint32_t control;
    int32_t value, index;
} pxs_ui_event;

/* What to draw, as pxs/ui/draw.h describes it: kind, paint_kind, align and lines are those of ui::Command and ui::Paint. */
typedef struct pxs_ui_command {
    int32_t kind, paint_kind, align, bold, whole, lines;
    uint32_t color_from, color_to;
    uint32_t stop_first, stop_count, point_first, point_count, text_first, text_size;
    double x, y, w, h, center_x, center_y, from_x, from_y, to_x, to_y, radius, width, start, sweep, size;
    double ax, ay, bx, by, paint_radius;
} pxs_ui_command;
typedef struct pxs_ui_stop {
    double at;
    uint32_t color;
} pxs_ui_stop;
typedef struct pxs_ui_drawing {
    uint32_t control, first_command, command_count;
} pxs_ui_drawing;
/* The controls to draw again, in the order they were added. `points` holds x, y pairs; `point_first` and `point_count` count pairs. */
typedef struct pxs_ui_frame {
    const pxs_ui_drawing *drawings;
    size_t drawing_count;
    const pxs_ui_command *commands;
    size_t command_count;
    const pxs_ui_stop *stops;
    size_t stop_count;
    const double *points;
    size_t point_count;
    const char *text; /* UTF-8, each text followed by a NUL */
    size_t text_size;
} pxs_ui_frame;

PXS_API pxs_ui *pxs_ui_new(void);
PXS_API void pxs_ui_free(pxs_ui *ui);
/* The id of the new control (1 or more; it is above the others), or a status. */
PXS_API int pxs_ui_add(pxs_ui *ui, int kind);
PXS_API int pxs_ui_remove(pxs_ui *ui, int control); /* what was held on it is undone */

PXS_API int pxs_ui_set_bounds(pxs_ui *ui, int control, double x, double y, double w, double h);
PXS_API int pxs_ui_set_label(pxs_ui *ui, int control, const char *label);
PXS_API int pxs_ui_set_choices(pxs_ui *ui, int control, const char *const *choices, size_t count);
/* The range of the i-th number; a multi slider has one for all (min, max, step), and a range slider one for both. */
PXS_API int pxs_ui_set_range(pxs_ui *ui, int control, size_t number, const pxs_ui_range *range);
/* The numbers from outside, never signalled: knob value, spread; pad x, y; points pad x, y of each ball (their count sets the balls);
 * multi slider each bar (sets the bars); envelope attack, decay, sustain, release; colour r, g, b; fade progress elapsed, delay,
 * duration; range slider low, high; jog wheel its position in turns; step grid 0 or 1 for each cell, row after row; pads and piano the
 * level of each key; gradient position, r, g, b of each colour (sets them, 2 at least); anything else its value. */
PXS_API int pxs_ui_set_values(pxs_ui *ui, int control, const double *values, size_t count);
/* How many numbers it has; at most `capacity` are written. */
PXS_API int pxs_ui_get_values(const pxs_ui *ui, int control, double *values, size_t capacity);
PXS_API int pxs_ui_set_text(pxs_ui *ui, int control, const char *text); /* a text box or a readout */
/* A text box's text, or the number as shown: what a text entry starts from (free it). NULL for a control without one. */
PXS_API char *pxs_ui_text(const pxs_ui *ui, int control);
PXS_API int pxs_ui_set_flags(pxs_ui *ui, int control, int enabled, int read_only);
PXS_API int pxs_ui_set_accent(pxs_ui *ui, int control, uint32_t color); /* 0: the theme's */
PXS_API int pxs_ui_set_ball_color(pxs_ui *ui, int control, size_t ball, uint32_t color); /* a ball of a points pad; 0: its own hue */
PXS_API int pxs_ui_set_option(pxs_ui *ui, int control, int option, double value);
PXS_API int pxs_ui_flash(pxs_ui *ui, int control); /* a LED */
/* The keys of a curve, in time order (2 to 4096 of them) */
PXS_API int pxs_ui_set_keys(pxs_ui *ui, int control, const pxs_ui_key *keys, size_t count);
PXS_API int pxs_ui_get_keys(const pxs_ui *ui, int control, pxs_ui_key *keys, size_t capacity); /* how many there are */
/* From the selected key of a curve to the next: its easing (1: done, 0: no key selected) */
PXS_API int pxs_ui_set_curve(pxs_ui *ui, int control, int curve);

/* What the host's menu, colour sheet or text entry came back with */
PXS_API int pxs_ui_choose(pxs_ui *ui, int control, int index);
/* The colour a sheet is for, r, g, b: a swatch's, a picker's, or the selected one of a gradient. choose_color answers it (a picker
 * takes set_values). */
PXS_API int pxs_ui_get_color(const pxs_ui *ui, int control, double out[3]);
PXS_API int pxs_ui_choose_color(pxs_ui *ui, int control, double r, double g, double b);
PXS_API int pxs_ui_commit_text(pxs_ui *ui, int control, const char *text);
PXS_API int pxs_ui_text_rect(const pxs_ui *ui, int control, double out[4]); /* x, y, w, h; empty: it takes no text */

/* Input, as pxs/ui/surface.h: `seconds` is any steady clock, `pointer` tells fingers and buttons apart, `modifiers` is a mask of
 * pxs_ui_modifier. 1 when a control used it, 0 when none did, or a status. */
PXS_API int pxs_ui_down(pxs_ui *ui, double x, double y, double seconds, int device, int pointer, int modifiers);
PXS_API int pxs_ui_secondary(pxs_ui *ui, double x, double y); /* a right click: the control under it goes back to its default */
PXS_API int pxs_ui_move(pxs_ui *ui, double x, double y, int pointer, int modifiers);
PXS_API int pxs_ui_up(pxs_ui *ui, double x, double y, double seconds, int pointer, int modifiers);
PXS_API int pxs_ui_cancel(pxs_ui *ui, int pointer); /* a lost pointer; -1: all of them */
PXS_API int pxs_ui_hover(pxs_ui *ui, double x, double y);
PXS_API int pxs_ui_leave(pxs_ui *ui);
PXS_API int pxs_ui_wheel(pxs_ui *ui, double x, double y, double steps, int modifiers);
PXS_API int pxs_ui_press_key(pxs_ui *ui, int key, int modifiers); /* a pxs_ui_key_code, to the focused control */
PXS_API int pxs_ui_focus_next(pxs_ui *ui, int backwards);
PXS_API int pxs_ui_focus(const pxs_ui *ui);                      /* the focused control's id, 0: none */
PXS_API int pxs_ui_blur(pxs_ui *ui);                             /* the surface lost the keyboard: no ring */
PXS_API int pxs_ui_control_at(const pxs_ui *ui, double x, double y); /* 0: none */
PXS_API int pxs_ui_cursor(const pxs_ui *ui, double x, double y); /* ui::Cursor: default, vertical, horizontal, cross, text, hand */
PXS_API int pxs_ui_tick(pxs_ui *ui, double seconds);             /* 1: something looks different */
PXS_API int pxs_ui_animating(const pxs_ui *ui);
/* The next event, oldest first: 1 and `*out`, or 0 when there is none. */
PXS_API int pxs_ui_poll(pxs_ui *ui, pxs_ui_event *out);

PXS_API int pxs_ui_theme_preset(int preset, pxs_ui_theme *out); /* 0 graphite, 1 porcelain */
PXS_API int pxs_ui_set_theme(pxs_ui *ui, const pxs_ui_theme *theme);
/* The controls that look different from the last frame (`all`: every one). Valid until the next call of pxs_ui_paint. */
PXS_API const pxs_ui_frame *pxs_ui_paint(pxs_ui *ui, int all);

/* ---- the controls page -------------------------------------------------------------------------------------------------------- */

/* A control as pxs-core keeps and saves it (pxs/core/controls/control.h), a JSON object. These read it whole: what is of the wrong type is
 * the default, a number outside its bounds is brought within them, what is not a control's is left out. NULL: not a JSON object. Free it. */
PXS_API char *pxs_control_read(const char *json);
/* ... after what a page changed of its settings (`props`, the "edit" message's), kept within bounds */
PXS_API char *pxs_control_edit(const char *json, const char *props);
/* A JSON array of controls, read, with the groups that are missing or hold themselves put right. Same order. NULL: not an array */
PXS_API char *pxs_controls_tidy(const char *json);
/* What the filter editor of a tile offers (a JSON object: filters, ops, curves, max) */
PXS_API char *pxs_control_filter_catalog(void);

/* The server of a controls page without its sockets (pxs/core/controls/hub.h says what it asks and its protocol): HTTP, the code, the
 * origin, the WebSocket, how fast a client may talk, what each client has been told. The application opens the port and moves the bytes;
 * it says what the controls are and what changed; it takes each message of a client and does what it asks with its own engine. Time is
 * given (milliseconds that only go forward). After any call, write what pxs_control_hub_drain gives and take the messages.
 *
 *   id = open(peer) … receive(id, bytes) … closed(id)      tick() every 50 ms */
typedef struct pxs_control_hub pxs_control_hub;

PXS_API pxs_control_hub *pxs_control_hub_new(void);
PXS_API void pxs_control_hub_free(pxs_control_hub *hub);
PXS_API int pxs_control_pin_valid(const char *pin);                         /* 1: a code (4 to 32 letters or digits) */
PXS_API int pxs_control_hub_set_pin(pxs_control_hub *hub, const char *pin); /* "": none asked. PXS_ERR_REFUSED: not a code */
/* The page at /control and its Content-Security-Policy; `frameable`: a page of the same site may frame it */
PXS_API int pxs_control_hub_set_page(pxs_control_hub *hub, const char *html, const char *csp, int frameable);
/* The page at / (NULL: it goes to /control) */
PXS_API int pxs_control_hub_set_front_page(pxs_control_hub *hub, const char *html, const char *csp);
/* A JSON object, each member optional: name, sizes ({"knob":[2,2]…}), inspector ("always" or "onDemand"), sharedPage (one page for every
 * client), nameParts (1..4), maxFrame (bytes a message may have), maxClients (16), pingInterval (ms before a silent client is asked whether
 * it is there; 0: never) */
PXS_API int pxs_control_hub_set_options(pxs_control_hub *hub, const char *json);
/* The controls (an array, as saved, plus "reset": the tile has a reset button, and a "label" for each target), told to every client. Each
 * with an id of its own */
PXS_API int pxs_control_hub_set_controls(pxs_control_hub *hub, const char *json);
/* The numbers of a control now (at most 64): one, or those of a color, a pad (X, Y), an envelope, a row of sliders, the points of a pad */
PXS_API int pxs_control_hub_set_numbers(pxs_control_hub *hub, uint64_t id, const double *numbers, size_t count);
PXS_API int pxs_control_hub_set_text(pxs_control_hub *hub, uint64_t id, const char *text);
/* What the filters of a tile made of its last value, for the clients that watch it (the message "watch"). No stage: nothing to show */
PXS_API int pxs_control_hub_set_trace(pxs_control_hub *hub, uint64_t id, double in, const double *stages, size_t count);
PXS_API int pxs_control_hub_set_current_page(pxs_control_hub *hub, uint64_t id);

/* A connection accepted from an address: its id, 0: no room, close it */
PXS_API uint64_t pxs_control_hub_open(pxs_control_hub *hub, const char *peer, int64_t now_ms);
PXS_API int pxs_control_hub_receive(pxs_control_hub *hub, uint64_t client, const uint8_t *data, size_t size, int64_t now_ms);
PXS_API int pxs_control_hub_closed(pxs_control_hub *hub, uint64_t client); /* the connection is gone: its messages are dropped */
PXS_API int pxs_control_hub_reset(pxs_control_hub *hub);                   /* the port is closed: every client and wrong code forgotten */
PXS_API int pxs_control_hub_tick(pxs_control_hub *hub, int64_t now_ms);
PXS_API int pxs_control_hub_clients(const pxs_control_hub *hub); /* the WebSockets open */

typedef struct pxs_control_hub_out {
    uint64_t client;
    const uint8_t *data; /* valid until the next call with this hub */
    size_t size;
    int close; /* once written, close the connection (then pxs_control_hub_closed) */
} pxs_control_hub_out;

PXS_API int pxs_control_hub_drain(pxs_control_hub *hub, pxs_control_hub_out *out); /* 1 and what to write, in order; 0: nothing more */
/* The next message a client sent (its JSON text, free it) and who; NULL: none */
PXS_API char *pxs_control_hub_message(pxs_control_hub *hub, uint64_t *client);
PXS_API int pxs_control_hub_send(pxs_control_hub *hub, uint64_t client, const char *json); /* a message of the application's own */
/* This client shows a page of the application's: neither the controls nor the current page are told to it */
PXS_API int pxs_control_hub_leave_controls(pxs_control_hub *hub, uint64_t client);

/* ---- WebSocket ---------------------------------------------------------------------------------------------------------------- */

/* The Sec-WebSocket-Accept of a handshake, from the client's Sec-WebSocket-Key (free the string). */
PXS_API char *pxs_websocket_accept_key(const char *key);

#ifdef __cplusplus
}
#endif

#endif /* PXS_C_PXS_H */
