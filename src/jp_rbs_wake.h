/*
 * jp_rbs_wake.h — JetPilot v0.11.0 零注入短时唤醒模块 (RunningBoardServices)
 *
 * 纯 C11 static inline 实现，运行时通过 dlopen/dlsym 驱动 libobjc 与
 * RunningBoardServices.framework，零 -lobjc 链接依赖。
 * 仅申请单一属性 RBSDomainAttribute("com.apple.frontboard", "Bootstrap-Background")，
 * 退出时调用 invalidateSyncWithError: 同步释放并手动 objc_release。
 */

#ifndef JP_RBS_WAKE_H
#define JP_RBS_WAKE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <pthread.h>
#include <dlfcn.h>
#include <CoreFoundation/CoreFoundation.h>

#define JP_RBS_WAKE_DOMAIN      "com.apple.frontboard"
#define JP_RBS_WAKE_ATTR_NAME   "Bootstrap-Background"
#define JP_RBS_WAKE_EXPLANATION "JetPilotWakePulse"

typedef struct {
    void  *assertion;   /* retained RBSAssertion* (manual objc_release on invalidate) */
    pid_t  pid;
    int    acquired;
} jp_rbs_wake_handle_t;

#ifdef JP_RBS_WAKE_TEST_HOOKS
typedef int (*jp_rbs_wake_acquire_hook_t)(pid_t pid, jp_rbs_wake_handle_t *out,
                                          char *err_buf, size_t err_sz);
typedef int (*jp_rbs_wake_invalidate_hook_t)(jp_rbs_wake_handle_t *h,
                                             char *err_buf, size_t err_sz);
typedef int (*jp_rbs_wake_is_valid_hook_t)(const jp_rbs_wake_handle_t *h);

static jp_rbs_wake_acquire_hook_t    jp_rbs_test_acquire_fn    = NULL;
static jp_rbs_wake_invalidate_hook_t jp_rbs_test_invalidate_fn = NULL;
static jp_rbs_wake_is_valid_hook_t   jp_rbs_test_is_valid_fn   = NULL;
static int jp_rbs_test_wake_tick_us = 0;
static int jp_rbs_test_poll_step_us = 0;
#endif

typedef struct {
    int   ready;
    char  init_err[64];
    void *(*fn_objc_getClass)(const char *);
    void *(*fn_sel_registerName)(const char *);
    void *fn_objc_msgSend;
    void *(*fn_poolPush)(void);
    void (*fn_poolPop)(void *);
    void (*fn_objc_release)(void *);

    void *cls_RBSTarget;
    void *cls_RBSDomainAttribute;
    void *cls_RBSAssertion;
    void *cls_NSArray;

    void *sel_responds;
    void *sel_instResponds;
    void *sel_targetWithPid;
    void *sel_attrWithDomainName;
    void *sel_arrayWithObject;
    void *sel_alloc;
    void *sel_initWithExplTargetAttrs;
    void *sel_acquireWithError;
    void *sel_invalidateSyncWithError;
    void *sel_invalidate;
    void *sel_isValid;
    void *sel_release;
    void *sel_domain;
    void *sel_code;
    void *sel_UTF8String;
    int   has_invalidate_sync;
} jp_rbs_rt_t;

static pthread_once_t s_jp_rbs_rt_once = PTHREAD_ONCE_INIT;
static jp_rbs_rt_t    s_jp_rbs_rt;

static inline void jp_rbs_set_err(char *err_buf, size_t err_sz, const char *msg) {
    if (err_buf && err_sz > 0) {
        snprintf(err_buf, err_sz, "%s", msg ? msg : "unknown");
    }
}

static inline void jp_rbs_release_obj(const jp_rbs_rt_t *rt, void *obj) {
    if (!rt || !obj) return;
    if (rt->fn_objc_release) {
        rt->fn_objc_release(obj);
    } else if (rt->fn_objc_msgSend && rt->sel_release) {
        ((void (*)(void *, void *))rt->fn_objc_msgSend)(obj, rt->sel_release);
    }
}

static inline void jp_rbs_fmt_nserror(const jp_rbs_rt_t *rt, void *ns_err,
                                      char *err_buf, size_t err_sz, const char *fallback) {
    if (!err_buf || err_sz == 0) return;
    if (!rt || !rt->fn_objc_msgSend || !ns_err) {
        jp_rbs_set_err(err_buf, err_sz, fallback ? fallback : "unknown");
        return;
    }
    const char *dom_str = NULL;
    long code = 0;
    if (rt->sel_domain && rt->sel_UTF8String) {
        void *dom_obj = ((void *(*)(void *, void *))rt->fn_objc_msgSend)(ns_err, rt->sel_domain);
        if (dom_obj) {
            dom_str = ((const char *(*)(void *, void *))rt->fn_objc_msgSend)(dom_obj, rt->sel_UTF8String);
        }
    }
    if (rt->sel_code) {
        code = ((long (*)(void *, void *))rt->fn_objc_msgSend)(ns_err, rt->sel_code);
    }
    if (dom_str && dom_str[0] != '\0') {
        snprintf(err_buf, err_sz, "%s:%ld", dom_str, code);
    } else {
        snprintf(err_buf, err_sz, "%s:%ld", fallback ? fallback : "nserror", code);
    }
}

static void jp_rbs_rt_init(void) {
    memset(&s_jp_rbs_rt, 0, sizeof(s_jp_rbs_rt));
    jp_rbs_rt_t *rt = &s_jp_rbs_rt;

    void *h_objc = dlopen("/usr/lib/libobjc.A.dylib", RTLD_LAZY);
    if (!h_objc) {
        snprintf(rt->init_err, sizeof(rt->init_err), "dlopen_objc");
        return;
    }
    void *h_rbs = dlopen("/System/Library/PrivateFrameworks/RunningBoardServices.framework/RunningBoardServices", RTLD_LAZY);
    if (!h_rbs) {
        snprintf(rt->init_err, sizeof(rt->init_err), "dlopen_rbs");
        return;
    }

    rt->fn_objc_getClass    = (void *(*)(const char *))dlsym(h_objc, "objc_getClass");
    rt->fn_sel_registerName = (void *(*)(const char *))dlsym(h_objc, "sel_registerName");
    rt->fn_objc_msgSend     = dlsym(h_objc, "objc_msgSend");
    rt->fn_poolPush         = (void *(*)(void))dlsym(h_objc, "objc_autoreleasePoolPush");
    rt->fn_poolPop          = (void (*)(void *))dlsym(h_objc, "objc_autoreleasePoolPop");
    rt->fn_objc_release     = (void (*)(void *))dlsym(h_objc, "objc_release");

    if (!rt->fn_objc_getClass || !rt->fn_sel_registerName || !rt->fn_objc_msgSend) {
        snprintf(rt->init_err, sizeof(rt->init_err), "nosym_objc");
        return;
    }

    rt->cls_RBSTarget          = rt->fn_objc_getClass("RBSTarget");
    rt->cls_RBSDomainAttribute = rt->fn_objc_getClass("RBSDomainAttribute");
    rt->cls_RBSAssertion       = rt->fn_objc_getClass("RBSAssertion");
    rt->cls_NSArray            = rt->fn_objc_getClass("NSArray");
    if (!rt->cls_RBSTarget || !rt->cls_RBSDomainAttribute ||
        !rt->cls_RBSAssertion || !rt->cls_NSArray) {
        snprintf(rt->init_err, sizeof(rt->init_err), "noclass_rbs");
        return;
    }

    rt->sel_responds              = rt->fn_sel_registerName("respondsToSelector:");
    rt->sel_instResponds          = rt->fn_sel_registerName("instancesRespondToSelector:");
    rt->sel_targetWithPid         = rt->fn_sel_registerName("targetWithPid:");
    rt->sel_attrWithDomainName    = rt->fn_sel_registerName("attributeWithDomain:name:");
    rt->sel_arrayWithObject       = rt->fn_sel_registerName("arrayWithObject:");
    rt->sel_alloc                 = rt->fn_sel_registerName("alloc");
    rt->sel_initWithExplTargetAttrs = rt->fn_sel_registerName("initWithExplanation:target:attributes:");
    rt->sel_acquireWithError      = rt->fn_sel_registerName("acquireWithError:");
    rt->sel_invalidateSyncWithError = rt->fn_sel_registerName("invalidateSyncWithError:");
    rt->sel_invalidate            = rt->fn_sel_registerName("invalidate");
    rt->sel_isValid               = rt->fn_sel_registerName("isValid");
    rt->sel_release               = rt->fn_sel_registerName("release");
    rt->sel_domain                = rt->fn_sel_registerName("domain");
    rt->sel_code                  = rt->fn_sel_registerName("code");
    rt->sel_UTF8String            = rt->fn_sel_registerName("UTF8String");

    if (!rt->sel_responds || !rt->sel_instResponds || !rt->sel_targetWithPid ||
        !rt->sel_attrWithDomainName || !rt->sel_arrayWithObject || !rt->sel_alloc ||
        !rt->sel_initWithExplTargetAttrs || !rt->sel_acquireWithError || !rt->sel_isValid) {
        snprintf(rt->init_err, sizeof(rt->init_err), "nosel_rbs");
        return;
    }

    typedef bool (*jp_rbs_resp_fn)(void *, void *, void *);
    jp_rbs_resp_fn fn_resp = (jp_rbs_resp_fn)rt->fn_objc_msgSend;

    if (!fn_resp(rt->cls_RBSTarget, rt->sel_responds, rt->sel_targetWithPid) ||
        !fn_resp(rt->cls_RBSDomainAttribute, rt->sel_responds, rt->sel_attrWithDomainName) ||
        !fn_resp(rt->cls_NSArray, rt->sel_responds, rt->sel_arrayWithObject) ||
        !fn_resp(rt->cls_RBSAssertion, rt->sel_responds, rt->sel_alloc) ||
        !fn_resp(rt->cls_RBSAssertion, rt->sel_instResponds, rt->sel_initWithExplTargetAttrs) ||
        !fn_resp(rt->cls_RBSAssertion, rt->sel_instResponds, rt->sel_acquireWithError) ||
        !fn_resp(rt->cls_RBSAssertion, rt->sel_instResponds, rt->sel_isValid)) {
        snprintf(rt->init_err, sizeof(rt->init_err), "selector_missing");
        return;
    }

    rt->has_invalidate_sync = (rt->sel_invalidateSyncWithError &&
                               fn_resp(rt->cls_RBSAssertion, rt->sel_instResponds,
                                       rt->sel_invalidateSyncWithError)) ? 1 : 0;
    if (!rt->has_invalidate_sync) {
        if (!rt->sel_invalidate ||
            !fn_resp(rt->cls_RBSAssertion, rt->sel_instResponds, rt->sel_invalidate)) {
            snprintf(rt->init_err, sizeof(rt->init_err), "no_invalidate");
            return;
        }
    }

    rt->ready = 1;
}

static inline int jp_rbs_wake_acquire(pid_t pid, jp_rbs_wake_handle_t *out,
                                      char *err_buf, size_t err_sz) {
    if (err_buf && err_sz > 0) err_buf[0] = '\0';
    if (!out) {
        jp_rbs_set_err(err_buf, err_sz, "bad_out");
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (pid <= 0) {
        jp_rbs_set_err(err_buf, err_sz, "bad_pid");
        return -1;
    }

#ifdef JP_RBS_WAKE_TEST_HOOKS
    if (jp_rbs_test_acquire_fn) {
        return jp_rbs_test_acquire_fn(pid, out, err_buf, err_sz);
    }
#endif

    pthread_once(&s_jp_rbs_rt_once, jp_rbs_rt_init);
    const jp_rbs_rt_t *rt = &s_jp_rbs_rt;
    if (!rt->ready) {
        jp_rbs_set_err(err_buf, err_sz, rt->init_err[0] ? rt->init_err : "rt_not_ready");
        return -1;
    }

    void *pool = (rt->fn_poolPush && rt->fn_poolPop) ? rt->fn_poolPush() : NULL;
    CFStringRef cf_domain = CFStringCreateWithCString(kCFAllocatorDefault, JP_RBS_WAKE_DOMAIN,
                                                      kCFStringEncodingUTF8);
    CFStringRef cf_name   = CFStringCreateWithCString(kCFAllocatorDefault, JP_RBS_WAKE_ATTR_NAME,
                                                      kCFStringEncodingUTF8);
    CFStringRef cf_expl   = CFStringCreateWithCString(kCFAllocatorDefault, JP_RBS_WAKE_EXPLANATION,
                                                      kCFStringEncodingUTF8);
    if (!cf_domain || !cf_name || !cf_expl) {
        if (cf_expl) CFRelease(cf_expl);
        if (cf_name) CFRelease(cf_name);
        if (cf_domain) CFRelease(cf_domain);
        if (pool && rt->fn_poolPop) rt->fn_poolPop(pool);
        jp_rbs_set_err(err_buf, err_sz, "cfstr_alloc");
        return -1;
    }

    void *target = ((void *(*)(void *, void *, int))rt->fn_objc_msgSend)(
        rt->cls_RBSTarget, rt->sel_targetWithPid, (int)pid);
    void *dom_attr = ((void *(*)(void *, void *, void *, void *))rt->fn_objc_msgSend)(
        rt->cls_RBSDomainAttribute, rt->sel_attrWithDomainName,
        (void *)cf_domain, (void *)cf_name);
    void *attrs = (dom_attr != NULL)
        ? ((void *(*)(void *, void *, void *))rt->fn_objc_msgSend)(
              rt->cls_NSArray, rt->sel_arrayWithObject, dom_attr)
        : NULL;

    void *assertion = NULL;
    if (target && attrs) {
        void *raw_alloc = ((void *(*)(void *, void *))rt->fn_objc_msgSend)(
            rt->cls_RBSAssertion, rt->sel_alloc);
        if (raw_alloc) {
            assertion = ((void *(*)(void *, void *, void *, void *, void *))rt->fn_objc_msgSend)(
                raw_alloc, rt->sel_initWithExplTargetAttrs,
                (void *)cf_expl, target, attrs);
        }
    }

    if (!assertion) {
        CFRelease(cf_expl);
        CFRelease(cf_name);
        CFRelease(cf_domain);
        if (pool && rt->fn_poolPop) rt->fn_poolPop(pool);
        jp_rbs_set_err(err_buf, err_sz, "assertion_init");
        return -1;
    }

    void *ns_err = NULL;
    bool ok = ((bool (*)(void *, void *, void **))rt->fn_objc_msgSend)(
        assertion, rt->sel_acquireWithError, &ns_err);
    if (ok) {
        out->assertion = assertion;
        out->pid       = pid;
        out->acquired  = 1;
        CFRelease(cf_expl);
        CFRelease(cf_name);
        CFRelease(cf_domain);
        if (pool && rt->fn_poolPop) rt->fn_poolPop(pool);
        return 0;
    }

    jp_rbs_fmt_nserror(rt, ns_err, err_buf, err_sz, "acquire_fail");
    jp_rbs_release_obj(rt, assertion);
    CFRelease(cf_expl);
    CFRelease(cf_name);
    CFRelease(cf_domain);
    if (pool && rt->fn_poolPop) rt->fn_poolPop(pool);
    return -1;
}

static inline int jp_rbs_wake_invalidate(jp_rbs_wake_handle_t *h,
                                         char *err_buf, size_t err_sz) {
    if (err_buf && err_sz > 0) err_buf[0] = '\0';
    if (!h || !h->acquired || !h->assertion) {
        return 0;
    }

#ifdef JP_RBS_WAKE_TEST_HOOKS
    if (jp_rbs_test_invalidate_fn) {
        int rc = jp_rbs_test_invalidate_fn(h, err_buf, err_sz);
        h->assertion = NULL;
        h->acquired  = 0;
        return rc;
    }
#endif

    pthread_once(&s_jp_rbs_rt_once, jp_rbs_rt_init);
    const jp_rbs_rt_t *rt = &s_jp_rbs_rt;
    if (!rt->ready) {
        h->assertion = NULL;
        h->acquired  = 0;
        jp_rbs_set_err(err_buf, err_sz, "rt_not_ready");
        return -1;
    }

    void *assertion = h->assertion;
    h->assertion = NULL;
    h->acquired  = 0;

    void *pool = (rt->fn_poolPush && rt->fn_poolPop) ? rt->fn_poolPush() : NULL;
    int rc = 0;
    if (rt->has_invalidate_sync) {
        void *ns_err = NULL;
        bool ok = ((bool (*)(void *, void *, void **))rt->fn_objc_msgSend)(
            assertion, rt->sel_invalidateSyncWithError, &ns_err);
        if (!ok) {
            jp_rbs_fmt_nserror(rt, ns_err, err_buf, err_sz, "invalidate_fail");
            rc = -1;
        }
    } else {
        ((void (*)(void *, void *))rt->fn_objc_msgSend)(assertion, rt->sel_invalidate);
    }

    jp_rbs_release_obj(rt, assertion);
    if (pool && rt->fn_poolPop) rt->fn_poolPop(pool);
    return rc;
}

static inline int jp_rbs_wake_is_valid(const jp_rbs_wake_handle_t *h) {
    if (!h || !h->acquired || !h->assertion) {
        return 0;
    }

#ifdef JP_RBS_WAKE_TEST_HOOKS
    if (jp_rbs_test_is_valid_fn) {
        return jp_rbs_test_is_valid_fn(h);
    }
#endif

    pthread_once(&s_jp_rbs_rt_once, jp_rbs_rt_init);
    const jp_rbs_rt_t *rt = &s_jp_rbs_rt;
    if (!rt->ready) return 0;

    void *pool = (rt->fn_poolPush && rt->fn_poolPop) ? rt->fn_poolPush() : NULL;
    bool valid = ((bool (*)(void *, void *))rt->fn_objc_msgSend)(h->assertion, rt->sel_isValid);
    if (pool && rt->fn_poolPop) rt->fn_poolPop(pool);
    return valid ? 1 : 0;
}

#endif /* JP_RBS_WAKE_H */
