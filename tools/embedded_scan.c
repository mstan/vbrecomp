/* Portable exact-byte matcher for check_embedded_data.py. No guest execution.
 * Index every nontrivial 16-byte image window, then scan the program once.
 * The table keeps one exact original offset and a duplicate-seed count. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#ifdef _WIN32
#include <wchar.h>
#endif

#define WINDOW 16u
#define BASE UINT64_C(257)
typedef struct Entry { uint64_t hash; uint32_t offset_plus_one, copies; } Entry;

static unsigned char* read_all(FILE* file, size_t* size) {
    size_t used = 0, capacity = 1024 * 1024;
    unsigned char* data = (unsigned char*)malloc(capacity);
    if (!data) return NULL;
    for (;;) {
        size_t got = fread(data + used, 1, capacity - used, file);
        used += got;
        if (ferror(file)) { free(data); return NULL; }
        if (feof(file)) break;
        if (used == capacity) {
            unsigned char* grown;
            if (capacity > SIZE_MAX / 2) { free(data); return NULL; }
            capacity *= 2;
            grown = (unsigned char*)realloc(data, capacity);
            if (!grown) { free(data); return NULL; }
            data = grown;
        }
    }
    *size = used;
    return data;
}

static int arithmetic(const unsigned char* bytes, unsigned count, unsigned step) {
    unsigned i;
    for (i = 0; i < step; ++i) {
        unsigned p;
        unsigned delta = (unsigned char)(bytes[i + step] - bytes[i]);
        for (p = i + step; p + step < count; p += step)
            if ((unsigned char)(bytes[p + step] - bytes[p]) != delta) return 0;
    }
    return 1;
}

static int informative(const unsigned char* bytes) {
    unsigned char values[WINDOW], counts[WINDOW];
    unsigned distinct = 0, i, edges = 0, previous = bytes[0] & 1;
    for (i = 0; i < WINDOW; ++i) {
        unsigned j, bit;
        for (j = 0; j < distinct && values[j] != bytes[i]; ++j) {}
        if (j == distinct) { values[j] = bytes[i]; counts[j] = 0; ++distinct; }
        if (++counts[j] >= 12) return 0;
        for (bit = 0; bit < 8; ++bit) {
            unsigned value = (bytes[i] >> bit) & 1;
            edges += value != previous; previous = value;
        }
    }
    if (distinct <= 3 || edges <= 4) return 0;
    return !(arithmetic(bytes, WINDOW, 1) || arithmetic(bytes, WINDOW, 2)
             || arithmetic(bytes, WINDOW, 4));
}

static uint64_t window_hash(const unsigned char* bytes) {
    uint64_t hash = 0; unsigned i;
    for (i = 0; i < WINDOW; ++i) hash = hash * BASE + bytes[i];
    return hash;
}

static Entry* lookup(Entry* table, size_t mask, uint64_t hash,
                     const unsigned char* image, const unsigned char* bytes) {
    size_t at = (size_t)(hash ^ (hash >> 32)) & mask;
    while (table[at].offset_plus_one &&
           (table[at].hash != hash || memcmp(image + table[at].offset_plus_one - 1, bytes, WINDOW)))
        at = (at + 1) & mask;
    return table + at;
}

static int scan(FILE* original, FILE* binary) {
    size_t image_size = 0, binary_size = 0, capacity = 1, at, eligible = 0, unique = 0;
    size_t covered_end = 0;
    uint64_t power = 1, hash;
    Entry* table;
    unsigned i;
    unsigned char* image = read_all(original, &image_size);
    unsigned char* program = read_all(binary, &binary_size);
    if (!image || !program || image_size < WINDOW || image_size >= UINT32_MAX
        || image_size > SIZE_MAX / 2) {
        fputs("Cannot read inputs, or image exceeds the supported 32-bit size.\n", stderr);
        free(image); free(program); return 2;
    }
    while (capacity < image_size * 2) {
        if (capacity > SIZE_MAX / 2 / sizeof(Entry)) {
            free(image); free(program); return 2;
        }
        capacity *= 2;
    }
    table = (Entry*)calloc(capacity, sizeof(Entry));
    if (!table) { free(image); free(program); return 2; }
    for (i = 1; i < WINDOW; ++i) power *= BASE;
    hash = window_hash(image);
    for (at = 0; at + WINDOW <= image_size; ++at) {
        if (informative(image + at)) {
            Entry* entry = lookup(table, capacity - 1, hash, image, image + at);
            ++eligible;
            if (!entry->offset_plus_one) {
                entry->hash = hash; entry->offset_plus_one = (uint32_t)at + 1; ++unique;
            }
            ++entry->copies;
        }
        if (at + WINDOW < image_size) hash = (hash - image[at] * power) * BASE + image[at + WINDOW];
    }
    printf("S\t%zu\t%zu\n", eligible, unique);
    at = 0;
    hash = binary_size >= WINDOW ? window_hash(program) : 0;
    while (at + WINDOW <= binary_size) {
        Entry* entry = lookup(table, capacity - 1, hash, image, program + at);
        if (entry->offset_plus_one) {
            size_t source = entry->offset_plus_one - 1, length = WINDOW, next;
            while (at + length < binary_size && source + length < image_size
                   && program[at + length] == image[source + length]) ++length;
            if (at + length > covered_end) {
                printf("M\t%zu\t%zu\t%zu\t%u\n", at, source, length, entry->copies);
                covered_end = at + length;
            }
            /* Revisit boundary-overlapping windows, not covered interiors. */
            next = at + length - WINDOW + 1;
            at = next;
            if (at + WINDOW <= binary_size) hash = window_hash(program + at);
        } else {
            if (at + WINDOW < binary_size) hash = (hash - program[at] * power) * BASE + program[at + WINDOW];
            ++at;
        }
    }
    free(table); free(image); free(program);
    return ferror(stdout) ? 2 : 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    FILE *original, *binary; int result;
    if (argc != 3) return 2;
    original = _wfopen(argv[1], L"rb"); binary = _wfopen(argv[2], L"rb");
#else
int main(int argc, char** argv) {
    FILE *original, *binary; int result;
    if (argc != 3) return 2;
    original = fopen(argv[1], "rb"); binary = fopen(argv[2], "rb");
#endif
    if (!original || !binary) {
        if (original) fclose(original);
        if (binary) fclose(binary);
        fputs("Cannot open original image or program.\n", stderr); return 2;
    }
    result = scan(original, binary);
    fclose(original); fclose(binary); return result;
}
