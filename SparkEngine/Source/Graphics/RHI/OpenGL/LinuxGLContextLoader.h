/**
 * @file LinuxGLContextLoader.h
 * @brief Resolve the Linux context API only when GLDevice starts.
 */

#pragma once

#if defined(__linux__) && defined(SPARK_OPENGL_SUPPORT)

#include "OpenGLDevice.h"
#include <dlfcn.h>
#include <memory>
#include <string>

namespace Spark::RHI::OpenGL
{
    /// GLAD loads GL functions, but context creation and destruction use EGL or GLX.
    /// Keep both the context library and GLAD's libGL resident for the lifetime of
    /// the shared dispatch table. NullRHI never constructs it.
    class LinuxGLContextLoader
    {
      public:
        static const LinuxGLContextLoader& Get()
        {
            static const LinuxGLContextLoader loader;
            return loader;
        }

        const std::string& Error() const { return m_error; }

      private:
        LinuxGLContextLoader() = default;

        struct CloseLibrary
        {
            void operator()(void* handle) const { dlclose(handle); }
        };
        using Library = std::unique_ptr<void, CloseLibrary>;

        Library Open(const char* soname, const char* fallback)
        {
            Library library(dlopen(soname, RTLD_NOW | RTLD_LOCAL));
            if (!library)
            {
                const char* error = dlerror();
                m_error = error ? error : soname;
                library.reset(dlopen(fallback, RTLD_NOW | RTLD_LOCAL));
                if (library)
                {
                    m_error.clear();
                }
            }
            return library;
        }

        template <typename Proc> Proc Resolve(const char* name)
        {
            if (!m_error.empty())
            {
                return nullptr;
            }
            auto proc = reinterpret_cast<Proc>(dlsym(m_contextLibrary, name));
            if (!proc)
            {
                m_error = std::string("Missing OpenGL context entry point: ") + name;
            }
            return proc;
        }

        std::string m_error;
        const Library m_gl = Open("libGL.so.1", "libGL.so");
#ifdef SPARK_EGL_SUPPORT
        const Library m_egl = m_gl ? Open("libEGL.so.1", "libEGL.so") : nullptr;
        void* const m_contextLibrary = m_egl.get();
#else
        void* const m_contextLibrary = m_gl.get();
#endif

      public:
        // Use the platform declarations for the signatures without referencing
        // the functions at link time. An incomplete table is never called.
#define SPARK_GL_CONTEXT_PROC(name) decltype (&::name)(name) = Resolve<decltype(&::name)>(#name)
#ifdef SPARK_EGL_SUPPORT
        SPARK_GL_CONTEXT_PROC(eglGetCurrentContext);
        SPARK_GL_CONTEXT_PROC(eglGetCurrentDisplay);
        SPARK_GL_CONTEXT_PROC(eglGetCurrentSurface);
        SPARK_GL_CONTEXT_PROC(eglGetDisplay);
        SPARK_GL_CONTEXT_PROC(eglInitialize);
        SPARK_GL_CONTEXT_PROC(eglGetError);
        SPARK_GL_CONTEXT_PROC(eglGetProcAddress);
        SPARK_GL_CONTEXT_PROC(eglBindAPI);
        SPARK_GL_CONTEXT_PROC(eglChooseConfig);
        SPARK_GL_CONTEXT_PROC(eglCreatePbufferSurface);
        SPARK_GL_CONTEXT_PROC(eglCreateContext);
        SPARK_GL_CONTEXT_PROC(eglMakeCurrent);
        SPARK_GL_CONTEXT_PROC(eglDestroyContext);
        SPARK_GL_CONTEXT_PROC(eglDestroySurface);
        SPARK_GL_CONTEXT_PROC(eglTerminate);
#else
        SPARK_GL_CONTEXT_PROC(glXGetCurrentContext);
        SPARK_GL_CONTEXT_PROC(glXChooseFBConfig);
        SPARK_GL_CONTEXT_PROC(glXCreatePbuffer);
        SPARK_GL_CONTEXT_PROC(glXGetProcAddressARB);
        SPARK_GL_CONTEXT_PROC(glXGetVisualFromFBConfig);
        SPARK_GL_CONTEXT_PROC(glXCreateContext);
        SPARK_GL_CONTEXT_PROC(glXDestroyPbuffer);
        SPARK_GL_CONTEXT_PROC(glXMakeCurrent);
        SPARK_GL_CONTEXT_PROC(glXDestroyContext);
#endif
#undef SPARK_GL_CONTEXT_PROC
    };
} // namespace Spark::RHI::OpenGL

#endif
