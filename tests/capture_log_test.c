// Archivos de captura: nombres, rotación y límites, sobre un sistema de archivos en memoria.

#include "capture_log.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define TRIP_A "t0000000100000000-00000000"
#define TRIP_B "t0000000200000000-00000000"
#define TRIP_C "t0000000200000000-00000001"
#define FILE_OF(trip) "capture-" trip ".jsonl"
#define PART_OF(trip, part) "capture-" trip "-" part ".jsonl"

enum { MAX_FILES = 24, KEEP = 8192 };

typedef struct {
    char name[CAPTURE_LOG_NAME_MAX];
    uint64_t size;
    char data[KEEP]; // el principio
} file_t;

static struct {
    file_t files[MAX_FILES];
    size_t count;
    uint64_t free;
    unsigned calls; // cualquier operación
    unsigned appends;
    bool fail_append;
    bool fail_list;
    bool fail_remove;
    bool fail_free;
    char removed[MAX_FILES][CAPTURE_LOG_NAME_MAX];
    size_t removed_count;
} disk;

static file_t *find(const char *name)
{
    for (size_t i = 0; i < disk.count; ++i) {
        if (strcmp(disk.files[i].name, name) == 0) {
            return &disk.files[i];
        }
    }
    return NULL;
}

static file_t *create(const char *name, uint64_t size)
{
    assert(disk.count < MAX_FILES);
    file_t *file = &disk.files[disk.count++];
    memset(file, 0, sizeof *file);
    strcpy(file->name, name);
    file->size = size;
    return file;
}

static bool disk_append(void *context, const char *name, const char *data, size_t length)
{
    (void)context;
    ++disk.calls;
    ++disk.appends;
    if (disk.fail_append) {
        return false;
    }
    file_t *file = find(name);
    if (!file) {
        file = create(name, 0);
    }
    if (file->size + length < KEEP) {
        memcpy(file->data + file->size, data, length);
    }
    assert(data[length - 1] == '\n'); // nunca media línea
    file->size += length;
    disk.free -= length;
    return true;
}

static bool disk_list(void *context, void (*visit)(void *arg, const char *name, uint64_t size),
                      void *arg)
{
    (void)context;
    ++disk.calls;
    for (size_t i = 0; i < disk.count && !disk.fail_list; ++i) {
        visit(arg, disk.files[i].name, disk.files[i].size);
    }
    return !disk.fail_list;
}

static bool disk_remove(void *context, const char *name)
{
    (void)context;
    ++disk.calls;
    file_t *file = find(name);
    assert(file);
    if (disk.fail_remove) {
        return false;
    }
    strcpy(disk.removed[disk.removed_count++], name);
    disk.free += file->size;
    *file = disk.files[--disk.count];
    return true;
}

static bool disk_free(void *context, uint64_t *bytes)
{
    (void)context;
    ++disk.calls;
    *bytes = disk.free;
    return !disk.fail_free;
}

static const capture_fs_t FS = {disk_append, disk_list, disk_remove, disk_free, NULL};
static const capture_limits_t SMALL = {
    .max_file = CAPTURE_LOG_BUFFER, .max_total = 3 * CAPTURE_LOG_BUFFER, .reserve = 1000};
static capture_log_t capture;

static void start(void)
{
    memset(&disk, 0, sizeof disk);
    disk.free = 1u << 20;
    assert(capture_log_init(&capture, FS, &SMALL));
    capture_log_set_trip(&capture, TRIP_B);
}

// count líneas de 100 bytes.
static void add_lines(unsigned count)
{
    char line[101];
    memset(line, 'x', 99);
    line[99] = '\n';
    line[100] = '\0';
    while (count-- > 0) {
        capture_log_add(&capture, line, 100);
    }
}

static uint64_t capture_total(void)
{
    uint64_t total = 0;
    for (size_t i = 0; i < disk.count; ++i) {
        if (strncmp(disk.files[i].name, "capture-t", 9) == 0) {
            total += disk.files[i].size;
        }
    }
    return total;
}

static void test_buffer(void)
{
    start();
    assert(capture_log_flush(&capture)); // nada pendiente
    capture_log_add(&capture, "uno\n", 4);
    capture_log_add(&capture, "dos\n", 4);
    assert(disk.calls == 0);
    assert(capture_log_flush(&capture));
    file_t *file = find(FILE_OF(TRIP_B));
    assert(file && file->size == 8 && strcmp(file->data, "uno\ndos\n") == 0);
    assert(capture_log_flush(&capture) && file->size == 8); // no se repite

    // Sin flush, se vuelca al llenarse el búfer.
    start();
    add_lines(CAPTURE_LOG_BUFFER / 100 + 1);
    assert(disk.appends == 1);
    assert(capture_log_flush(&capture));
    assert(capture_total() == (CAPTURE_LOG_BUFFER / 100 + 1) * 100);
}

static void test_parts(void)
{
    start();
    for (unsigned i = 0; i < 9; ++i) { // 9 × 1000 bytes
        add_lines(10);
        assert(capture_log_flush(&capture));
    }
    assert(find(FILE_OF(TRIP_B))->size == 4000);
    assert(find(PART_OF(TRIP_B, "002"))->size == 4000);
    assert(find(PART_OF(TRIP_B, "003"))->size == 1000);
    assert(disk.count == 3 && disk.removed_count == 0);
}

static void test_total(void)
{
    start();
    // En desorden: el orden del directorio no importa.
    create(PART_OF(TRIP_A, "002"), 3000);
    create(FILE_OF(TRIP_A), 3000);
    create("telemetry.jsonl", 900000);
    create(TRIP_A ".jsonl", 900000);
    create("capture-otra.txt", 900000);
    create("capture-notas.jsonl", 900000);
    const size_t others = 4;
    for (unsigned i = 0; i < 30; ++i) {
        add_lines(10);
        assert(capture_log_flush(&capture));
        assert(capture_total() <= SMALL.max_total);
        assert(find(FILE_OF(TRIP_A)) == NULL || find(PART_OF(TRIP_A, "002")));
    }
    assert(strcmp(disk.removed[0], FILE_OF(TRIP_A)) == 0);
    assert(strcmp(disk.removed[1], PART_OF(TRIP_A, "002")) == 0);
    assert(strcmp(disk.removed[2], FILE_OF(TRIP_B)) == 0);
    assert(strcmp(disk.removed[3], PART_OF(TRIP_B, "002")) == 0);
    assert(find("telemetry.jsonl") && find(TRIP_A ".jsonl") && find("capture-otra.txt") &&
           find("capture-notas.jsonl"));
    assert(disk.count <= others + 3);
}

static void test_current_is_never_removed(void)
{
    start();
    // Tras borrar la NVS, el número de arranque vuelve a empezar: lo nuevo parece antiguo.
    create(FILE_OF("t0000000900000000-00000000"), 2 * CAPTURE_LOG_BUFFER + 1);
    add_lines(1);
    assert(capture_log_flush(&capture));
    assert(find(FILE_OF(TRIP_B)));
    assert(disk.removed_count == 1 && strstr(disk.removed[0], "t00000009"));
}

static void test_low_space(void)
{
    start();
    disk.free = SMALL.reserve + SMALL.max_file - 1;
    add_lines(1);
    assert(!capture_log_flush(&capture));
    assert(capture.failed && disk.appends == 0);

    // Con una captura antigua, se borra y hay lugar.
    start();
    disk.free = SMALL.reserve + SMALL.max_file - 1;
    create(FILE_OF(TRIP_A), 500);
    add_lines(1);
    assert(capture_log_flush(&capture));
    assert(!find(FILE_OF(TRIP_A)) && find(FILE_OF(TRIP_B)));
}

static void expect_suspended(void)
{
    add_lines(1);
    assert(!capture_log_flush(&capture));
    assert(capture.failed);
    const unsigned calls = disk.calls;
    disk.fail_append = disk.fail_list = disk.fail_remove = disk.fail_free = false;
    add_lines(200);
    capture_log_set_trip(&capture, TRIP_C);
    add_lines(1);
    assert(!capture_log_flush(&capture));
    assert(disk.calls == calls);
}

static void test_failures(void)
{
    start();
    disk.fail_append = true;
    expect_suspended();
    start();
    disk.fail_list = true;
    expect_suspended();
    start();
    disk.fail_free = true;
    expect_suspended();
    start();
    create(FILE_OF(TRIP_A), SMALL.max_total);
    disk.fail_remove = true;
    expect_suspended();
}

static void test_trips(void)
{
    start();
    add_lines(1);
    capture_log_set_trip(&capture, TRIP_B); // el mismo
    add_lines(1);
    capture_log_set_trip(&capture, TRIP_C);
    add_lines(1);
    assert(capture_log_flush(&capture));
    assert(find(FILE_OF(TRIP_B))->size == 200);
    assert(find(FILE_OF(TRIP_C))->size == 100);
}

static void test_bad_trip(void)
{
    static const char *const bad[] = {NULL, "", "../x", "viaje", "t0000000100000000-0000000g",
                                      TRIP_A "x"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        start();
        capture_log_set_trip(&capture, bad[i]);
        add_lines(1);
        assert(capture_log_flush(&capture));
        assert(disk.calls == 0 && !capture.failed);
    }
}

static void test_init(void)
{
    const capture_limits_t defaults = CAPTURE_LIMITS_DEFAULT;
    assert(defaults.max_file == 4194304 && defaults.max_total == 67108864);
    assert(capture_log_init(&capture, FS, &defaults));
    capture_limits_t limits = SMALL;
    limits.max_file = CAPTURE_LOG_BUFFER - 1; // un volcado no cabría
    assert(!capture_log_init(&capture, FS, &limits));
    limits = SMALL;
    limits.max_total = limits.max_file - 1;
    assert(!capture_log_init(&capture, FS, &limits));
    assert(!capture_log_init(&capture, (capture_fs_t){0}, &SMALL));
    assert(!capture_log_init(NULL, FS, &SMALL));
}

int main(void)
{
    test_buffer();
    test_parts();
    test_total();
    test_current_is_never_removed();
    test_low_space();
    test_failures();
    test_trips();
    test_bad_trip();
    test_init();
    puts("capture_log: OK");
    return 0;
}
