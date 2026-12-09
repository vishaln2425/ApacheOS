/*
 * Android system-property shim (LD_PRELOAD) for bionic programs on ApacheOS.
 * There is no Android init/property service, so vendor blobs (libhardware's HAL
 * variant lookup, the PowerVR driver, gralloc) would see every property empty.
 * This serves them from the stock vendor build.prop plus ApacheOS overrides.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROP_NAME_MAX 32
#define PROP_VALUE_MAX 92
#define MAX_PROPS 1024

typedef struct prop_info {
    char name[96];
    char value[PROP_VALUE_MAX];
    unsigned serial;
} prop_info;

static prop_info props[MAX_PROPS];
static int nprops;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static prop_info *lookup(const char *name)
{
    for (int i = 0; i < nprops; i++)
        if (!strcmp(props[i].name, name)) return &props[i];
    return NULL;
}

static void put(const char *name, const char *value)
{
    prop_info *p = lookup(name);
    if (!p) {
        if (nprops >= MAX_PROPS) return;
        p = &props[nprops++];
        snprintf(p->name, sizeof p->name, "%s", name);
    }
    snprintf(p->value, sizeof p->value, "%s", value);
    p->serial += 2;
}

static void load_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '#' || *s == '\n' || !*s) continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char *v = eq + 1;
        v[strcspn(v, "\r\n")] = 0;
        put(s, v);
    }
    fclose(f);
}

static void init(void)
{
    load_file("/mnt/vendor/default.prop");
    load_file("/mnt/vendor/build.prop");
    load_file("/etc/apacheos/android.prop");
}

static int trace = -1;

const prop_info *__system_property_find(const char *name)
{
    pthread_once(&once, init);
    pthread_mutex_lock(&lock);
    prop_info *p = lookup(name);
    pthread_mutex_unlock(&lock);
    if (trace < 0) trace = getenv("PROPSHIM_TRACE") != NULL;
    if (trace) fprintf(stderr, "prop %s = %s\n", name, p ? p->value : "(unset)");
    return p;
}

int __system_property_read(const prop_info *pi, char *name, char *value)
{
    if (name) snprintf(name, PROP_NAME_MAX, "%s", pi->name);
    size_t n = strlen(pi->value);
    memcpy(value, pi->value, n + 1);
    return (int)n;
}

void __system_property_read_callback(const prop_info *pi,
                                     void (*cb)(void *, const char *, const char *, unsigned),
                                     void *cookie)
{
    cb(cookie, pi->name, pi->value, pi->serial);
}

int __system_property_get(const char *name, char *value)
{
    const prop_info *p = __system_property_find(name);
    if (!p) {
        value[0] = 0;
        return 0;
    }
    return __system_property_read(p, NULL, value);
}

int __system_property_set(const char *name, const char *value)
{
    pthread_once(&once, init);
    pthread_mutex_lock(&lock);
    put(name, value);
    pthread_mutex_unlock(&lock);
    return 0;
}

int __system_property_foreach(void (*fn)(const prop_info *, void *), void *cookie)
{
    pthread_once(&once, init);
    for (int i = 0; i < nprops; i++) fn(&props[i], cookie);
    return 0;
}

unsigned __system_property_serial(const prop_info *pi)
{
    return pi->serial;
}

unsigned __system_property_area_serial(void)
{
    return 1;
}

int __system_properties_init(void)
{
    pthread_once(&once, init);
    return 0;
}
