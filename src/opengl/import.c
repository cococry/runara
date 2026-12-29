/*
 * Copyright (c) 2026 Luca Machiedo
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#define _POSIX_C_SOURCE 200809L
#define GL_GLEXT_PROTOTYPES
#include "runara/opengl.h"
#include "src/internal.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

struct rn_gl_importer {
  EGLDisplay                display;
  EGLContext                context;
  bool                      modifiers;
  PFNEGLCREATEIMAGEKHRPROC  create_image;
  PFNEGLDESTROYIMAGEKHRPROC destroy_image;
  void (*storage)(GLenum, EGLImageKHR, const GLint *);
  void (*bind)(GLenum, EGLImageKHR);
  PFNEGLCREATESYNCKHRPROC           create_sync;
  PFNEGLDESTROYSYNCKHRPROC          destroy_sync;
  PFNEGLWAITSYNCKHRPROC             wait_sync;
  PFNEGLDUPNATIVEFENCEFDANDROIDPROC duplicate_fence;
};

/* DRM_FORMAT_MOD_INVALID denotes an implicit layout. */
#define IMPLICIT_MODIFIER UINT64_C(0x00ffffffffffffff)

static bool _egl_extension(EGLDisplay display, const char *name) {
  const char *extensions = eglQueryString(display, EGL_EXTENSIONS);
  if (!extensions)
    return false;
  size_t len = strlen(name);
  for (const char *p = extensions; (p = strstr(p, name)); p += len)
    if ((p == extensions || p[-1] == ' ') && (!p[len] || p[len] == ' '))
      return true;
  return false;
}

static bool _gl_extension(const char *name) {
  GLint count = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &count);
  for (GLint i = 0; i < count; i++) {
    const char *extension = (const char *)glGetStringi(GL_EXTENSIONS, i);
    if (extension && !strcmp(extension, name))
      return true;
  }
  return false;
}

static bool _current(const struct rn_gl_importer *renderer) {
  return eglGetCurrentDisplay() == renderer->display &&
         eglGetCurrentContext() == renderer->context;
}

static bool _init(struct rn_gl_importer *renderer) {
  EGLDisplay display = eglGetCurrentDisplay();
  renderer->display = display;
  renderer->context = eglGetCurrentContext();
  if (display == EGL_NO_DISPLAY || renderer->context == EGL_NO_CONTEXT ||
      !glGetString(GL_VERSION))
    return false;

  /* SHM needs only OpenGL, while DMA-BUF support depends on this display and
   * context.
   */
  if (!_egl_extension(display, "EGL_EXT_image_dma_buf_import"))
    return true;

  renderer->modifiers =
      _egl_extension(display, "EGL_EXT_image_dma_buf_import_modifiers");
  renderer->create_image =
      (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
  renderer->destroy_image =
      (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
  if (_gl_extension("GL_EXT_EGL_image_storage"))
    renderer->storage =
        (void (*)(GLenum, EGLImageKHR, const GLint *))eglGetProcAddress(
            "glEGLImageTargetTexStorageEXT");
  if (_gl_extension("GL_OES_EGL_image"))
    renderer->bind = (void (*)(GLenum, EGLImageKHR))eglGetProcAddress(
        "glEGLImageTargetTexture2DOES");

  if (_egl_extension(display, "EGL_ANDROID_native_fence_sync")) {
    renderer->create_sync =
        (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
    renderer->destroy_sync =
        (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
    renderer->duplicate_fence =
        (PFNEGLDUPNATIVEFENCEFDANDROIDPROC)eglGetProcAddress(
            "eglDupNativeFenceFDANDROID");
    if (_egl_extension(display, "EGL_KHR_wait_sync"))
      renderer->wait_sync =
          (PFNEGLWAITSYNCKHRPROC)eglGetProcAddress("eglWaitSyncKHR");
  }
  return true;
}

bool rn_gl_import_context_current(const struct rn_state_t *state) {
  return state && state->gl_importer && _current(state->gl_importer);
}

rn_result_t rn_gl_prepare_imports(struct rn_state_t *state) {
  if (!state || state->backend_type != RN_RENDER_BACKEND_OPENGL)
    return RN_ERROR_INVALID_ARGUMENT;
  if (state->gl_importer)
    return _current(state->gl_importer) ? RN_OK : RN_ERROR_BAD_STATE;
  struct rn_gl_importer *importer =
      state->allocator.alloc(sizeof(*importer), state->allocator.ctx);
  if (!importer)
    return RN_ERROR_OUT_OF_MEMORY;
  *importer = (struct rn_gl_importer){0};
  if (!_init(importer)) {
    state->allocator.free(importer, state->allocator.ctx);
    return RN_ERROR_BAD_STATE;
  }
  state->gl_importer = importer;
  return RN_OK;
}

static void *_load_gl(const char *name) {
  __eglMustCastToProperFunctionPointerType proc = eglGetProcAddress(name);
  void                                    *address;
  _Static_assert(sizeof(address) == sizeof(proc), "incompatible GL loader");
  memcpy(&address, &proc, sizeof(address));
  return address;
}

bool rn_gl_import_backend(struct rn_state_t                   *state,
                          const struct rn_gl_import_options_t *options) {
  if (!options->display || !options->context ||
      options->display != eglGetCurrentDisplay() ||
      options->context != eglGetCurrentContext())
    return false;
  return rn_gl_prepare_imports(state) == RN_OK &&
         rn_gl_init_import_backend(state, _load_gl);
}

static rn_result_t _wait(const struct rn_gl_importer *renderer, int fence) {
  if (fence < 0)
    return RN_OK;
  if (renderer->create_sync && renderer->wait_sync && renderer->destroy_sync) {
    /* EGL takes ownership of the duplicate, never the caller's fd. */
    int fd = fcntl(fence, F_DUPFD_CLOEXEC, 0);
    if (fd < 0)
      return RN_ERROR_INVALID_ARGUMENT;
    const EGLint attrs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, fd, EGL_NONE};
    EGLSyncKHR   sync = renderer->create_sync(
        renderer->display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
    if (sync == EGL_NO_SYNC_KHR) {
      close(fd);
      return RN_ERROR_BACKEND;
    }
    EGLint ok = renderer->wait_sync(renderer->display, sync, 0);
    renderer->destroy_sync(renderer->display, sync);
    return ok ? RN_OK : RN_ERROR_BACKEND;
  }

  /* Drivers without server-side waits still need the producer to finish. */
  struct pollfd pfd = {.fd = fence, .events = POLLIN};
  int           status;
  do {
    status = poll(&pfd, 1, -1);
  } while (status < 0 && errno == EINTR);
  return status == 1 && pfd.revents == POLLIN ? RN_OK : RN_ERROR_BACKEND;
}

static EGLImageKHR _create_image(const struct rn_gl_importer      *renderer,
                                 const struct rn_gl_dmabuf_desc_t *desc) {
  static const EGLint fd[] = {
      EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE1_FD_EXT,
      EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE3_FD_EXT};
  static const EGLint mod[] = {
      EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
      EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT};
  EGLint   attrs[6 + 4 * 10 + 1] = {EGL_WIDTH,
                                    desc->width,
                                    EGL_HEIGHT,
                                    desc->height,
                                    EGL_LINUX_DRM_FOURCC_EXT,
                                    desc->format};
  unsigned n = 6;
  bool     modifiers = renderer->modifiers;
  if (!modifiers &&
      (desc->plane_count > 3 ||
       (desc->modifier != IMPLICIT_MODIFIER && desc->modifier != 0)))
    return EGL_NO_IMAGE_KHR;
  for (uint32_t i = 0; i < desc->plane_count; i++) {
    /* Each plane's offset and pitch follow its fd in the EGL extension. */
    attrs[n++] = fd[i];
    attrs[n++] = desc->planes[i].fd;
    attrs[n++] = fd[i] + 1;
    attrs[n++] = desc->planes[i].offset;
    attrs[n++] = fd[i] + 2;
    attrs[n++] = desc->planes[i].stride;
    if (modifiers && desc->modifier != IMPLICIT_MODIFIER) {
      attrs[n++] = mod[i];
      attrs[n++] = (EGLint)desc->modifier;
      attrs[n++] = mod[i] + 1;
      attrs[n++] = (EGLint)(desc->modifier >> 32);
    }
  }
  attrs[n] = EGL_NONE;
  return renderer->create_image(renderer->display, EGL_NO_CONTEXT,
                                EGL_LINUX_DMA_BUF_EXT, NULL, attrs);
}

static rn_result_t _import_dmabuf(const struct rn_gl_importer      *renderer,
                                  const struct rn_gl_dmabuf_desc_t *desc) {
  if (!renderer->create_image || !renderer->destroy_image ||
      (!renderer->storage && !renderer->bind))
    return RN_ERROR_BACKEND;

  for (uint32_t i = 0; i < desc->plane_count; i++)
    if (desc->planes[i].fd < 0 || !desc->planes[i].stride ||
        desc->planes[i].stride > INT_MAX || desc->planes[i].offset > INT_MAX)
      return RN_ERROR_INVALID_ARGUMENT;

  EGLImageKHR image = _create_image(renderer, desc);
  if (image == EGL_NO_IMAGE_KHR)
    return RN_ERROR_BACKEND;
  if (renderer->storage)
    renderer->storage(GL_TEXTURE_2D, image, NULL);
  else
    renderer->bind(GL_TEXTURE_2D, image);

  /* The texture retains the backing storage after the EGLImage is destroyed. */
  renderer->destroy_image(renderer->display, image);
  return _wait(renderer, desc->acquire_fence_fd);
}

static rn_result_t _upload_shm(const struct rn_gl_shm_desc_t *info,
                               const struct rn_box_u32_t *regions,
                               size_t region_count, bool update) {
  uint32_t stride = info->stride;
  if ((uint64_t)info->width * 4 > stride ||
      (uint64_t)(info->height - 1) * stride + (uint64_t)info->width * 4 >
          info->size)
    return RN_ERROR_INVALID_ARGUMENT;

  const struct rn_box_u32_t full = {0, 0, info->width, info->height};
  if (!regions) {
    regions = &full;
    region_count = 1;
  }
  if (!update && (region_count != 1 || regions[0].x || regions[0].y ||
                  regions[0].width != info->width ||
                  regions[0].height != info->height))
    return RN_ERROR_INVALID_ARGUMENT;

  /* Validate all damage before changing any pixels. */
  for (size_t i = 0; i < region_count; i++) {
    const struct rn_box_u32_t *box = &regions[i];
    if (!box->width || !box->height || box->x >= info->width ||
        box->y >= info->height || box->width > info->width - box->x ||
        box->height > info->height - box->y)
      return RN_ERROR_INVALID_ARGUMENT;
  }
  if (!region_count)
    return RN_OK;

  /* SHM pointers are client memory even when the host has a PBO bound. */
  GLint pbo, alignment, row_length, skip_rows, skip_pixels, swap_bytes;
  glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &pbo);
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
  glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skip_rows);
  glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skip_pixels);
  glGetIntegerv(GL_UNPACK_SWAP_BYTES, &swap_bytes);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, stride / 4);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_FALSE);

  if (!update) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, info->width, info->height, 0,
                 GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, NULL);
    if (info->opaque)
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);
  }
  /* GL row lengths are in pixels. Odd byte strides require separate rows. */
  for (size_t i = 0; i < region_count; i++) {
    const struct rn_box_u32_t *box = &regions[i];
    uint32_t step = stride % 4 ? 1 : box->height;
    for (uint32_t y = box->y; y < box->y + box->height; y += step) {
      const uint8_t *pixels = (const uint8_t *)info->data +
                              (size_t)y * stride + (size_t)box->x * 4;
      glTexSubImage2D(GL_TEXTURE_2D, 0, box->x, y, box->width, step, GL_BGRA,
                      GL_UNSIGNED_INT_8_8_8_8_REV, pixels);
    }
  }

  glPixelStorei(GL_UNPACK_SWAP_BYTES, swap_bytes);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, skip_pixels);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, skip_rows);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, row_length);
  glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
  return RN_OK;
}

static rn_result_t _import(struct rn_state_t                *state,
                           const struct rn_gl_dmabuf_desc_t *dma,
                           const struct rn_gl_shm_desc_t    *shm,
                           const struct rn_box_u32_t        *regions,
                           size_t                            region_count,
                           struct rn_image_t                *image) {
  if (!state || !image)
    return RN_ERROR_INVALID_ARGUMENT;
  uint32_t width = dma ? dma->width : shm->width;
  uint32_t height = dma ? dma->height : shm->height;
  if (!width || !height || width > INT_MAX || height > INT_MAX ||
      (dma &&
       (!dma->plane_count || dma->plane_count > RN_GL_DMABUF_MAX_PLANES ||
        dma->acquire_fence_fd < -1)) ||
      (shm && !shm->data))
    return RN_ERROR_INVALID_ARGUMENT;
  if (state->renderer.frame_active)
    return RN_ERROR_BAD_STATE;
  rn_result_t result = rn_gl_prepare_imports(state);
  if (result != RN_OK)
    return result;

  bool update = image->width || image->height;
  if (update && (!shm || !rn_gl_is_shm(state, image) || image->width != width ||
                 image->height != height || image->opaque != shm->opaque))
    return RN_ERROR_INVALID_ARGUMENT;

  GLint previous;
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
  GLuint texture = update ? rn_gl_image_texture(state, image) : 0;
  if (!update)
    glGenTextures(1, &texture);
  if (!texture)
    return RN_ERROR_BACKEND;

  glBindTexture(GL_TEXTURE_2D, texture);
  result = dma ? _import_dmabuf(state->gl_importer, dma)
               : _upload_shm(shm, regions, region_count, update);
  if (result == RN_OK && !update) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  glBindTexture(GL_TEXTURE_2D, previous);
  if (glGetError() != GL_NO_ERROR)
    result = RN_ERROR_BACKEND;
  if (update)
    return result;

  if (result == RN_OK)
    result = rn_image_from_gl_texture(state, texture, width, height, image);
  if (result != RN_OK) {
    glDeleteTextures(1, &texture);
    return result;
  }
  rn_gl_adopt_texture(state, image, shm != NULL);
  image->premultiplied = dma ? dma->premultiplied : true;
  image->opaque = shm && shm->opaque;
  return RN_OK;
}

rn_result_t rn_gl_image_from_dmabuf(struct rn_state_t                *state,
                                    const struct rn_gl_dmabuf_desc_t *desc,
                                    struct rn_image_t                *image) {
  return desc ? _import(state, desc, NULL, NULL, 0, image)
              : RN_ERROR_INVALID_ARGUMENT;
}

rn_result_t rn_gl_image_acquire_dmabuf(struct rn_state_t       *state,
                                       const struct rn_image_t *image,
                                       int acquire_fence_fd) {
  if (!state || !image || acquire_fence_fd < -1)
    return RN_ERROR_INVALID_ARGUMENT;
  if (state->renderer.frame_active || !rn_gl_import_context_current(state))
    return RN_ERROR_BAD_STATE;
  if (!rn_gl_is_dmabuf(state, image))
    return RN_ERROR_INVALID_ARGUMENT;
  return _wait(state->gl_importer, acquire_fence_fd);
}

rn_result_t rn_gl_image_upload_shm(struct rn_state_t             *state,
                                   const struct rn_gl_shm_desc_t *desc,
                                   const struct rn_box_u32_t     *regions,
                                   size_t                         region_count,
                                   struct rn_image_t             *image) {
  return desc ? _import(state, NULL, desc, regions, region_count, image)
              : RN_ERROR_INVALID_ARGUMENT;
}

static int _release_fence(const struct rn_gl_importer *renderer) {
  if (!renderer->create_sync || !renderer->destroy_sync ||
      !renderer->duplicate_fence)
    return -1;
  EGLSyncKHR sync = renderer->create_sync(renderer->display,
                                          EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);
  if (sync == EGL_NO_SYNC_KHR)
    return -1;
  glFlush();
  int fd = renderer->duplicate_fence(renderer->display, sync);
  renderer->destroy_sync(renderer->display, sync);
  return fd;
}

int rn_gl_export_release_fence(struct rn_state_t *state) {
  if (!rn_gl_import_context_current(state))
    return -1;
  int fd = _release_fence(state->gl_importer);
  if (fd < 0)
    glFinish();
  return fd;
}
