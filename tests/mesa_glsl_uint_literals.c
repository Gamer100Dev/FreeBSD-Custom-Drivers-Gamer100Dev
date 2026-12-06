/* Compile independent GLSL boundary cases against the selected Mesa library. */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glcorearb.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static const struct {
    int version;
    const char *expression;
    bool strict, compatibility;
} cases[] = {
    {150, "u * 1 + 0", false, true},
    {150, "1 * u + 0", false, true},
    {150, "7 + u", false, true},
    {150, "u + 2147483647", false, true},
    {150, "u + 0u", true, true},
    {150, "u * i", false, false},
    {150, "u + -1", false, false},
    {150, "u - 1", false, false},
    {150, "u / 1", false, false},
    {150, "u % 1", false, false},
    {150, "(v * 1).x", false, false},
    {140, "u * 1 + 0", false, false},
    {330, "u * 1 + 0", false, false},
    {150, "u + uint(i)", true, true},
};

int
main(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[1], "on") && strcmp(argv[1], "off"))) {
        fprintf(stderr, "Usage: %s on|off\n", argv[0]);
        return 2;
    }
    const bool enabled = !strcmp(argv[1], "on");
    EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
    const EGLint config_attrs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
    const EGLint context_attrs[] = {EGL_CONTEXT_MAJOR_VERSION, 3,
        EGL_CONTEXT_MINOR_VERSION, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK,
        EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLConfig config;
    EGLint count;
    if (!eglInitialize(display, NULL, NULL) || !eglBindAPI(EGL_OPENGL_API) ||
        !eglChooseConfig(display, config_attrs, &config, 1, &count) || !count) {
        fprintf(stderr, "Cannot initialize surfaceless EGL (0x%x)\n", eglGetError());
        return 1;
    }
    EGLContext ctx = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attrs);
    if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
        fprintf(stderr, "Cannot bind desktop GL 3.3 (0x%x)\n", eglGetError());
        return 1;
    }
    PFNGLCREATESHADERPROC create = (PFNGLCREATESHADERPROC)eglGetProcAddress("glCreateShader");
    PFNGLSHADERSOURCEPROC source = (PFNGLSHADERSOURCEPROC)eglGetProcAddress("glShaderSource");
    PFNGLCOMPILESHADERPROC compile = (PFNGLCOMPILESHADERPROC)eglGetProcAddress("glCompileShader");
    PFNGLGETSHADERIVPROC query = (PFNGLGETSHADERIVPROC)eglGetProcAddress("glGetShaderiv");
    PFNGLDELETESHADERPROC destroy = (PFNGLDELETESHADERPROC)eglGetProcAddress("glDeleteShader");
    if (!create || !source || !compile || !query || !destroy)
        return 1;

    int failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char body[256];
        snprintf(body, sizeof(body), "#version %d\nuniform uint u; uniform int i; uniform uvec2 v;\n"
            "void main() { uint x = %s; gl_Position = vec4(float(x)); }",
            cases[i].version, cases[i].expression);
        const char *input = body;
        GLuint shader = create(GL_VERTEX_SHADER);
        source(shader, 1, &input, NULL);
        compile(shader);
        GLint status = 0;
        query(shader, GL_COMPILE_STATUS, &status);
        destroy(shader);
        if ((status == GL_TRUE) != (enabled ? cases[i].compatibility : cases[i].strict)) {
            fprintf(stderr, "GLSL %d, %s: unexpected compile status %d\n",
                cases[i].version, cases[i].expression, status);
            ++failures;
        }
    }
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(display, ctx);
    eglTerminate(display);
    return failures != 0;
}
