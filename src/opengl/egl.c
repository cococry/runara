#include "src/profiling.h"

#ifdef _WIN32
#include <windows.h>
#define RN_EGL_CALL WINAPI
#else
#include <dlfcn.h>
#define RN_EGL_CALL
#endif

#include "runara/opengl.h"
#include "src/internal.h"

#include <string.h>

enum { RN_EGL_EXTENSIONS = 0x3055, RN_EGL_BUFFER_AGE = 0x313d };

typedef void(RN_EGL_CALL *egl_proc_t)(void);
typedef egl_proc_t(RN_EGL_CALL *egl_get_proc_t)(const char *name);
typedef const char *(RN_EGL_CALL *egl_query_string_t)(void   *display,
                                                      int32_t name);
typedef uint32_t(RN_EGL_CALL *egl_query_surface_t)(void *display, void *surface,
                                                   int32_t  name,
                                                   int32_t *value);
typedef uint32_t(RN_EGL_CALL *egl_swap_t)(void *display, void *surface);
typedef uint32_t(RN_EGL_CALL *egl_swap_damage_t)(void *display, void *surface,
                                                 int32_t *rects, int32_t count);

struct rn_egl_target_t {
  struct rn_allocator_t allocator;
  void                 *display, *surface;
#ifdef _WIN32
  HMODULE library;
#else
  void *library;
#endif
  egl_query_surface_t query_surface;
  egl_swap_t          swap_buffers;
  egl_swap_damage_t   swap_damage;
};

static bool        _has_extension(const char *extensions, const char *name);
static unsigned    _buffer_age(void *user);
static rn_result_t _present(void *user, uint32_t width, uint32_t height,
                            const struct rn_damage_t *damage);
static void        _destroy(void *user);

static bool _has_extension(const char *extensions, const char *name) {
  if (!extensions)
    return false;

  size_t len = strlen(name);
  for (const char *p = extensions; (p = strstr(p, name)); p += len) {
    if ((p == extensions || p[-1] == ' ') && (p[len] == '\0' || p[len] == ' '))
      return true;
  }

  return false;
}

static unsigned _buffer_age(void *user) {
  const struct rn_egl_target_t *egl = user;
  int32_t                       age = 0;
  if (!egl->query_surface ||
      !egl->query_surface(egl->display, egl->surface, RN_EGL_BUFFER_AGE,
                          &age) ||
      age < 0)
    return 0;

  return (unsigned)age;
}

static rn_result_t _present(void *user, uint32_t width, uint32_t height,
                            const struct rn_damage_t *damage) {
  (void)width;
  const struct rn_egl_target_t *egl = user;
  if (!egl->swap_damage || !damage) {
    RN_PROFILE_SCOPE_NAMED("Runara EGL: eglSwapBuffers");
    return egl->swap_buffers(egl->display, egl->surface) ? RN_OK
                                                         : RN_ERROR_BACKEND;
  }

  int32_t rects[RN_DAMAGE_RECTS * 4];
  for (size_t i = 0; i < damage->count; i++) {
    const struct rn_damage_rect_t *rect = &damage->rects[i];
    rects[i * 4] = rect->x;
    rects[i * 4 + 1] = (int32_t)height - rect->y - (int32_t)rect->height;
    rects[i * 4 + 2] = (int32_t)rect->width;
    rects[i * 4 + 3] = (int32_t)rect->height;
  }

  RN_PROFILE_SCOPE_NAMED("Runara EGL: eglSwapBuffersWithDamage");
  return egl->swap_damage(egl->display, egl->surface, rects,
                          (int32_t)damage->count)
             ? RN_OK
             : RN_ERROR_BACKEND;
}

static void _destroy(void *user) {
  struct rn_egl_target_t *egl = user;
#ifndef _WIN32
  if (egl->library)
    dlclose(egl->library);
#endif
  egl->allocator.free(egl, egl->allocator.ctx);
}

rn_result_t rn_gl_egl_damage_target_create(struct rn_state_t *state,
                                           void *display, void *surface,
                                           struct rn_damage_target_t **out) {
  if (!state || !display || !surface || !out)
    return RN_ERROR_INVALID_ARGUMENT;

  *out = NULL;
  if (!state->damage || state->backend_type != RN_RENDER_BACKEND_OPENGL ||
      state->renderer.frame_active)
    return RN_ERROR_BAD_STATE;

  struct rn_egl_target_t *egl =
      state->allocator.alloc(sizeof(*egl), state->allocator.ctx);
  if (!egl)
    return RN_ERROR_OUT_OF_MEMORY;

  *egl = (struct rn_egl_target_t){
      .allocator = state->allocator, .display = display, .surface = surface};
#ifdef _WIN32
  egl->library = GetModuleHandleA("libEGL.dll");
  if (!egl->library)
    egl->library = GetModuleHandleA("EGL.dll");
#else
  egl->library = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_LOCAL);
#endif
  rn_result_t result = RN_ERROR_BACKEND;
  if (!egl->library)
    goto fail;

#ifdef _WIN32
  egl_query_string_t query_string =
      (egl_query_string_t)(egl_proc_t)GetProcAddress(egl->library,
                                                     "eglQueryString");
  egl_get_proc_t get_proc = (egl_get_proc_t)(egl_proc_t)GetProcAddress(
      egl->library, "eglGetProcAddress");
  egl_swap_t swap_buffers =
      (egl_swap_t)(egl_proc_t)GetProcAddress(egl->library, "eglSwapBuffers");
  egl_query_surface_t query_surface =
      (egl_query_surface_t)(egl_proc_t)GetProcAddress(egl->library,
                                                      "eglQuerySurface");
#else
  egl_query_string_t  query_string;
  egl_get_proc_t      get_proc;
  egl_swap_t          swap_buffers;
  egl_query_surface_t query_surface;
  void               *symbol = dlsym(egl->library, "eglQueryString");
  memcpy(&query_string, &symbol, sizeof(query_string));
  symbol = dlsym(egl->library, "eglGetProcAddress");
  memcpy(&get_proc, &symbol, sizeof(get_proc));
  symbol = dlsym(egl->library, "eglSwapBuffers");
  memcpy(&swap_buffers, &symbol, sizeof(swap_buffers));
  symbol = dlsym(egl->library, "eglQuerySurface");
  memcpy(&query_surface, &symbol, sizeof(query_surface));
#endif

  if (!query_string || !swap_buffers || !get_proc)
    goto fail;

  egl->swap_buffers = swap_buffers;
  const char *extensions = query_string(egl->display, RN_EGL_EXTENSIONS);
  if (_has_extension(extensions, "EGL_EXT_buffer_age") ||
      _has_extension(extensions, "EGL_KHR_partial_update"))
    egl->query_surface = query_surface;

  if (_has_extension(extensions, "EGL_KHR_swap_buffers_with_damage"))
    egl->swap_damage =
        (egl_swap_damage_t)get_proc("eglSwapBuffersWithDamageKHR");

  if (!egl->swap_damage &&
      _has_extension(extensions, "EGL_EXT_swap_buffers_with_damage"))
    egl->swap_damage =
        (egl_swap_damage_t)get_proc("eglSwapBuffersWithDamageEXT");

  const struct rn_present_impl_t present = {
      .user = egl,
      .buffer_age = _buffer_age,
      .present = _present,
      .destroy = _destroy,
  };
  result = rn_damage_target_create(state, &present, out);
  if (result == RN_OK)
    return RN_OK;

fail:
  _destroy(egl);
  return result;
}
