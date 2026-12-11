#ifndef PS5T_JSON_H
#define PS5T_JSON_H

#include <stddef.h>

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } jtype;

typedef struct jval {
    jtype t;
    int b;
    double n;
    char *s;
    char *key;
    struct jval *child;
    struct jval *next;
} jval;

jval *json_parse(const char *text, size_t len);
void json_free(jval *v);
jval *json_get(const jval *obj, const char *key);
const char *json_str(const jval *obj, const char *key, const char *def);
double json_num(const jval *obj, const char *key, double def);
long long json_clamp(double v, long long lo, long long hi);
long long json_int(const jval *obj, const char *key, long long def, long long lo, long long hi);
int json_bool(const jval *obj, const char *key, int def);
int json_len(const jval *arr);

#endif
