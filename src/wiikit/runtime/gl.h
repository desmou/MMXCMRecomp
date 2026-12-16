// wiikit runtime — the OpenGL core functions the renderer uses, loaded
// through SDL (video.cpp defines them and gl_load fills them in).
#pragma once
#if defined(_WIN32) || defined(__linux__)
#define WIIKIT_GL41 1
#define SDL_OPENGL_1_NO_PROTOTYPES
#define SDL_OPENGL_1_FUNCTION_TYPEDEFS
#include <SDL3/SDL_opengl.h>
#else
#include <GL/glcorearb.h>
#endif

#define WIIKIT_GL_CORE(X)                                                                          \
    X(PFNGLSTENCILFUNCPROC, glStencilFunc)                                                          \
    X(PFNGLSTENCILOPPROC, glStencilOp)                                                              \
    X(PFNGLGETINTEGERVPROC, glGetIntegerv)                                                          \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)                                            \
    X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers)                                                \
    X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer)                                                \
    X(PFNGLGETRENDERBUFFERPARAMETERIVPROC, glGetRenderbufferParameteriv)                            \
    X(PFNGLDELETERENDERBUFFERSPROC, glDeleteRenderbuffers)                                          \
    X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, glRenderbufferStorageMultisample)                   \
    X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer)                                  \
    X(PFNGLGETERRORPROC, glGetError)                                                                \
    X(PFNGLGETSTRINGPROC, glGetString)                                                              \
    X(PFNGLENABLEPROC, glEnable)                                                                    \
    X(PFNGLDISABLEPROC, glDisable)                                                                  \
    X(PFNGLVIEWPORTPROC, glViewport)                                                                \
    X(PFNGLVIEWPORTINDEXEDFPROC, glViewportIndexedf)                                                \
    X(PFNGLSCISSORPROC, glScissor)                                                                  \
    X(PFNGLCLEARPROC, glClear)                                                                      \
    X(PFNGLCLEARCOLORPROC, glClearColor)                                                            \
    X(PFNGLCLEARDEPTHPROC, glClearDepth)                                                            \
    X(PFNGLCOLORMASKPROC, glColorMask)                                                              \
    X(PFNGLDEPTHMASKPROC, glDepthMask)                                                              \
    X(PFNGLDEPTHFUNCPROC, glDepthFunc)                                                              \
    X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate)                                              \
    X(PFNGLBLENDEQUATIONPROC, glBlendEquation)                                                      \
    X(PFNGLLOGICOPPROC, glLogicOp)                                                                  \
    X(PFNGLCULLFACEPROC, glCullFace)                                                                \
    X(PFNGLFRONTFACEPROC, glFrontFace)                                                              \
    X(PFNGLPIXELSTOREIPROC, glPixelStorei)                                                          \
    X(PFNGLDRAWARRAYSPROC, glDrawArrays)                                                            \
    X(PFNGLDRAWELEMENTSBASEVERTEXPROC, glDrawElementsBaseVertex)                                    \
    X(PFNGLMULTIDRAWARRAYSPROC, glMultiDrawArrays)                                                  \
    X(PFNGLMULTIDRAWELEMENTSBASEVERTEXPROC, glMultiDrawElementsBaseVertex)                          \
    X(PFNGLCREATESHADERPROC, glCreateShader)                                                        \
    X(PFNGLSHADERSOURCEPROC, glShaderSource)                                                        \
    X(PFNGLCOMPILESHADERPROC, glCompileShader)                                                      \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                                          \
    X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                                                \
    X(PFNGLDELETESHADERPROC, glDeleteShader)                                                        \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram)                                                      \
    X(PFNGLATTACHSHADERPROC, glAttachShader)                                                        \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram)                                                          \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                                                        \
    X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                                              \
    X(PFNGLPROGRAMPARAMETERIPROC, glProgramParameteri)                                              \
    X(PFNGLDELETEPROGRAMPROC, glDeleteProgram)                                                      \
    X(PFNGLGETPROGRAMBINARYPROC, glGetProgramBinary)                                                \
    X(PFNGLPROGRAMBINARYPROC, glProgramBinary)                                                      \
    X(PFNGLUSEPROGRAMPROC, glUseProgram)                                                            \
    X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation)                                            \
    X(PFNGLGETUNIFORMBLOCKINDEXPROC, glGetUniformBlockIndex)                                        \
    X(PFNGLUNIFORMBLOCKBINDINGPROC, glUniformBlockBinding)                                          \
    X(PFNGLPROGRAMUNIFORM1IPROC, glProgramUniform1i)                                                \
    X(PFNGLPROGRAMUNIFORM1FPROC, glProgramUniform1f)                                                \
    X(PFNGLDISABLEVERTEXATTRIBARRAYPROC, glDisableVertexAttribArray)                                \
    X(PFNGLPROGRAMUNIFORM4IPROC, glProgramUniform4i)                                                \
    X(PFNGLGENBUFFERSPROC, glGenBuffers)                                                            \
    X(PFNGLBINDBUFFERPROC, glBindBuffer)                                                            \
    X(PFNGLBUFFERDATAPROC, glBufferData)                                                            \
    X(PFNGLBUFFERSUBDATAPROC, glBufferSubData)                                                      \
    X(PFNGLBINDBUFFERBASEPROC, glBindBufferBase)                                                    \
    X(PFNGLFENCESYNCPROC, glFenceSync)                                                              \
    X(PFNGLCLIENTWAITSYNCPROC, glClientWaitSync)                                                    \
    X(PFNGLDELETESYNCPROC, glDeleteSync)                                                            \
    X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays)                                                  \
    X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray)                                                  \
    X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)                                  \
    X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                                          \
    X(PFNGLVERTEXATTRIBIPOINTERPROC, glVertexAttribIPointer)                                        \
    X(PFNGLGENTEXTURESPROC, glGenTextures)                                                          \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture)                                                      \
    X(PFNGLBINDTEXTUREPROC, glBindTexture)                                                          \
    X(PFNGLTEXIMAGE2DPROC, glTexImage2D)                                                            \
    X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D)                                                      \
    X(PFNGLTEXPARAMETERIPROC, glTexParameteri)                                                      \
    X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap)                                                    \
    X(PFNGLDELETETEXTURESPROC, glDeleteTextures)                                                    \
    X(PFNGLGETTEXIMAGEPROC, glGetTexImage)                                                          \
    X(PFNGLREADPIXELSPROC, glReadPixels)                                                            \
    X(PFNGLGENSAMPLERSPROC, glGenSamplers)                                                          \
    X(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri)                                              \
    X(PFNGLSAMPLERPARAMETERFPROC, glSamplerParameterf)                                              \
    X(PFNGLBINDSAMPLERPROC, glBindSampler)                                                          \
    X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)                                                  \
    X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D)                                        \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)                                                  \
    X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer)                                                  \
    X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)

#ifdef WIIKIT_GL41
#define WIIKIT_GL_FUNCS(X) WIIKIT_GL_CORE(X) \
    X(PFNGLBINDBUFFERRANGEPROC, glBindBufferRange) \
    X(PFNGLMAPBUFFERRANGEPROC, glMapBufferRange) \
    X(PFNGLUNMAPBUFFERPROC, glUnmapBuffer)
#else
#define WIIKIT_GL_FUNCS(X) WIIKIT_GL_CORE(X) \
    X(PFNGLBUFFERSTORAGEPROC, glBufferStorage) \
    X(PFNGLMAPBUFFERRANGEPROC, glMapBufferRange) \
    X(PFNGLDEBUGMESSAGECALLBACKPROC, glDebugMessageCallback)
#endif

#define WIIKIT_GL_DECLARE(T, n) extern T n;
WIIKIT_GL_FUNCS(WIIKIT_GL_DECLARE)
#undef WIIKIT_GL_DECLARE
