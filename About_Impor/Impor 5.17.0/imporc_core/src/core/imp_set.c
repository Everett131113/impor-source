/* imp_set.c —— ImporC 核心 · 集合实现
 *
 * 空槽 / 墓碑用两个「永远不会作为值出现」的位型表示：它们落在 NaN 空间的
 * tag 6 和 tag 7 —— 这两个 tag 值层没用到，所以不可能和真实键撞上。
 * 用指针哨兵（比如 NULL）是不行的：NULL 在 8 位值里和 nil 的位型太近，
 * 一不小心就会被某个 tag 比较当成真值。
 */
#include "imp_set.h"

#include <string.h>

#include "imp_alloc.h"
#include "imp_obj.h"

#define SET_EMPTY (IMP_NAN_SPACE | ((ImpV)6u << IMP_TAG_SHIFT))
#define SET_TOMB  (IMP_NAN_SPACE | ((ImpV)7u << IMP_TAG_SHIFT))

#define SET_MIN_CAP 8u
#define SET_LOAD_NUM 7u     /* 装载因子 7/10 */
#define SET_LOAD_DEN 10u

static ImpSetO *as_set(ImpV v)
{
    ImpSetO *s;
    if (!imp_v_is_ptr(v)) return NULL;
    s = (ImpSetO *)imp_v_as_ptr(v);
    if (imp_obj_of(s)->type != IMP_OT_SET) return NULL;
    return s;
}

/* ---------------- GC 回调 ---------------- */

static void set_trace(ImpObj *o, void (*mark)(ImpV))
{
    ImpSetO *s = (ImpSetO *)imp_obj_payload(o);
    size_t i;
    for (i = 0; i < s->cap; i++) {
        ImpV v = s->slots[i];
        if (v == SET_EMPTY || v == SET_TOMB) continue;
        mark(v);
    }
}

static void set_release(ImpObj *o)
{
    ImpSetO *s = (ImpSetO *)imp_obj_payload(o);
    if (s->slots) imp_free(s->slots);
    s->slots = NULL;
    s->cap = s->mask = s->n = s->dead = 0;
}

/* ---------------- 内部：查槽 ---------------- */

/* 返回槽位下标；*found 表示是否命中已有元素 */
static size_t probe(ImpSetO *s, ImpV key, int *found)
{
    size_t mask = s->mask;
    size_t i = (size_t)imp_v_hash(key) & mask;
    size_t first_tomb = (size_t)-1;
    for (;;) {
        ImpV v = s->slots[i];
        if (v == SET_EMPTY) break;
        if (v == SET_TOMB) {
            if (first_tomb == (size_t)-1) first_tomb = i;
        } else if (imp_v_equal(v, key)) {
            *found = 1;
            return i;
        }
        i = (i + 1) & mask;     /* 线性探测：对 cache 最友好 */
    }
    *found = 0;
    return first_tomb != (size_t)-1 ? first_tomb : i;
}

static int set_resize(ImpSetO *s, size_t want)
{
    size_t cap = SET_MIN_CAP;
    ImpV *slots;
    size_t i;

    while (cap < want) cap *= 2;
    if (cap < SET_MIN_CAP) cap = SET_MIN_CAP;
    slots = (ImpV *)imp_alloc(cap * sizeof(ImpV));
    if (!slots) return -1;
    for (i = 0; i < cap; i++) slots[i] = SET_EMPTY;

    if (s->slots) {
        size_t mask = cap - 1;
        for (i = 0; i < s->cap; i++) {
            ImpV v = s->slots[i];
            size_t j;
            if (v == SET_EMPTY || v == SET_TOMB) continue;
            j = (size_t)imp_v_hash(v) & mask;
            while (slots[j] != SET_EMPTY) j = (j + 1) & mask;
            slots[j] = v;
        }
        imp_free(s->slots);
    }
    s->slots = slots;
    s->cap = cap;
    s->mask = cap - 1;
    s->dead = 0;
    return 0;
}

/* ---------------- 公开接口 ---------------- */

ImpV imp_set_obj_new(size_t hint)
{
    ImpSetO *s = (ImpSetO *)imp_obj_new(IMP_OT_SET, sizeof(ImpSetO));
    if (!s) return imp_v_nil();
    s->slots = NULL;
    s->cap = s->mask = s->n = s->dead = s->cursor = 0;
    if (set_resize(s, hint ? hint * 2 : SET_MIN_CAP) != 0) return imp_v_nil();
    return imp_v_ptr(s);
}

int imp_set_obj_add(ImpV set, ImpV v)
{
    ImpSetO *s = as_set(set);
    int found = 0;
    size_t i;
    if (!s) return -1;
    if (v == SET_EMPTY || v == SET_TOMB) return -1;

    if ((s->n + s->dead + 1) * SET_LOAD_DEN > s->cap * SET_LOAD_NUM) {
        size_t want = (s->n + 1) * SET_LOAD_DEN / SET_LOAD_NUM + 1;
        imp_gc_push_temp(set);
        if (set_resize(s, want) != 0) { imp_gc_pop_temps(1); return -1; }
        imp_gc_pop_temps(1);
    }
    i = probe(s, v, &found);
    if (found) return 0;
    if (s->slots[i] == SET_TOMB) s->dead--;
    s->slots[i] = v;
    s->n++;
    imp_gc_barrier_val(set, v);
    return 1;
}

int imp_set_obj_has(ImpV set, ImpV v)
{
    ImpSetO *s = as_set(set);
    int found = 0;
    if (!s) return 0;
    if (v == SET_EMPTY || v == SET_TOMB) return 0;
    probe(s, v, &found);
    return found;
}

int imp_set_obj_del(ImpV set, ImpV v)
{
    ImpSetO *s = as_set(set);
    int found = 0;
    size_t i;
    if (!s) return 0;
    if (v == SET_EMPTY || v == SET_TOMB) return 0;
    i = probe(s, v, &found);
    if (!found) return 0;
    s->slots[i] = SET_TOMB;
    s->n--;
    s->dead++;
    /* 墓碑太多就重排一次，否则探测链会越来越长 */
    if (s->dead > s->cap / 4 && s->dead > s->n) {
        imp_gc_push_temp(set);
        set_resize(s, s->cap);
        imp_gc_pop_temps(1);
    }
    return 1;
}

size_t imp_set_obj_len(ImpV set)
{
    ImpSetO *s = as_set(set);
    return s ? s->n : 0;
}

void imp_set_obj_clear(ImpV set)
{
    ImpSetO *s = as_set(set);
    size_t i;
    if (!s) return;
    for (i = 0; i < s->cap; i++) s->slots[i] = SET_EMPTY;
    s->n = 0;
    s->dead = 0;
    s->cursor = 0;
}

int imp_set_obj_iter(ImpV set, size_t *cursor, ImpV *out)
{
    ImpSetO *s = as_set(set);
    size_t i;
    if (!s || !cursor) return 0;
    for (i = *cursor; i < s->cap; i++) {
        ImpV v = s->slots[i];
        if (v == SET_EMPTY || v == SET_TOMB) continue;
        *cursor = i + 1;
        if (out) *out = v;
        return 1;
    }
    *cursor = s->cap;
    return 0;
}

void imp_set_init(void)
{
    imp_gc_register_type(IMP_OT_SET, set_trace, set_release);
}