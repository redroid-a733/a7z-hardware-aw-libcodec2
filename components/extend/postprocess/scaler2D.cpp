/*
 * This confidential and proprietary software should be used
 * under the licensing agreement from Allwinner Technology.

 * Copyright (C) 2024-2034 Allwinner Technology Limited
 * All rights reserved.

 * Author:zhengwanyu <zhengwanyu@allwinnertech.com>

 * The entire notice above must be reproduced on all authorised
 * copies and copies may only be made to the extent permitted
 * by a licensing agreement from Allwinner Technology Limited.
 */

#ifdef __ANDROID__
//#define LOG_TAG "AWScalerChannel2D"
#include <log/log.h>
#define AWLOG  ALOGD
#define AWLOGV ALOGV
#else
#define AWLOG printf
#endif

#include "scaler2D.hpp"
#include "drm_fourcc.h"
#include "vdecoder.h"


#define ALIGN(x, a) (((x) + (a - 1)) & ~(a - 1))

static const char *
eglErrorString(EGLint code)
{
#define MYERRCODE(x) case x: return #x;
    switch (code) {
    MYERRCODE(EGL_SUCCESS)
    MYERRCODE(EGL_NOT_INITIALIZED)
    MYERRCODE(EGL_BAD_ACCESS)
    MYERRCODE(EGL_BAD_ALLOC)
    MYERRCODE(EGL_BAD_ATTRIBUTE)
    MYERRCODE(EGL_BAD_CONTEXT)
    MYERRCODE(EGL_BAD_CONFIG)
    MYERRCODE(EGL_BAD_CURRENT_SURFACE)
    MYERRCODE(EGL_BAD_DISPLAY)
    MYERRCODE(EGL_BAD_SURFACE)
    MYERRCODE(EGL_BAD_MATCH)
    MYERRCODE(EGL_BAD_PARAMETER)
    MYERRCODE(EGL_BAD_NATIVE_PIXMAP)
    MYERRCODE(EGL_BAD_NATIVE_WINDOW)
    MYERRCODE(EGL_CONTEXT_LOST)
    default:
        return "unknown";
    }
#undef MYERRCODE
}

static int
checkEglErrorState(void)
{
    EGLint code;

    code = eglGetError();
    if (code != EGL_SUCCESS) {
        AWLOG("EGL error state: %s (0x%04lx)\n",
            eglErrorString(code), (long)code);
        return -1;
    }

    return 0;
}

static const char *
glErrorString(EGLint code)
{
#define MYERRCODE(x) case x: return #x;
    switch (code) {
    MYERRCODE(GL_NO_ERROR);
    MYERRCODE(GL_INVALID_ENUM);
    MYERRCODE(GL_INVALID_VALUE);
    MYERRCODE(GL_INVALID_OPERATION);
    MYERRCODE(GL_STACK_OVERFLOW_KHR);
    MYERRCODE(GL_STACK_UNDERFLOW_KHR);
    MYERRCODE(GL_OUT_OF_MEMORY);
    default:
        return "unknown";
}
#undef MYERRCODE
}


static int checkGlErrorState(void)
{
    EGLint code;

    code = glGetError();
    if (code != GL_NO_ERROR) {
        AWLOG("GL error state: %s (0x%04lx)\n",
            glErrorString(code), (long)code);
        return -1;
    }

    return 0;
}

static int getHalPixelFormat(int format) {
    int type = HAL_PIXEL_FORMAT_YV12;
    switch (format)
    {
        case PIXEL_FORMAT_YV12:
        {
            type = HAL_PIXEL_FORMAT_YV12;
            break;
        }
        default:
            break;
    }
  return type;
}

Scaler2D::Scaler2D()
{
    initEGL();
}

Scaler2D::~Scaler2D()
{
    destroyEGL();
}

int Scaler2D::initEGL(void)
{
    EGLConfig config;
    EGLint num_config;

    mEglDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (mEglDisplay == EGL_NO_DISPLAY) {
        checkEglErrorState();
        AWLOG("Error: No display found!\n");
        return -1;
    }


    EGLint eglMajor, eglMinor;
    if (!eglInitialize(mEglDisplay,
        &eglMajor, &eglMinor)) {
        AWLOG("Error: eglInitialise failed!\n");
        return -1;
    }
    AWLOG("support EGL version: %d.%d\n", eglMajor, eglMinor);

    AWLOG("EGL Version: \"%s\"\n",
           eglQueryString(mEglDisplay, EGL_VERSION));
    AWLOG("EGL Vendor: \"%s\"\n",
           eglQueryString(mEglDisplay, EGL_VENDOR));
    AWLOG("EGL Extensions: \"%s\"\n",
           eglQueryString(mEglDisplay, EGL_EXTENSIONS));
    AWLOG("\n\n\n");

    /*if (!eglBindAPI (EGL_OPENGL_ES_API)) {
        AWLOG("failed to bind api EGL_OPENGL_ES_API\n");
        return -1;
    }*/

    EGLint const config_attribute_list[] = {
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_BUFFER_SIZE, 32,
        EGL_DEPTH_SIZE, 24,
        EGL_NONE
    };
    eglChooseConfig(mEglDisplay, config_attribute_list, &config, 1, &num_config);
    if (num_config < 1) {
        AWLOG("No matching egl configs found\n");
        return -1;
    }
    if (!config) {
        AWLOG("get matching config failed");
        return -1;
    }

    static const EGLint context_attribute_list[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE
    };
    mEglContext = eglCreateContext(mEglDisplay, config, EGL_NO_CONTEXT, context_attribute_list);
    if (mEglContext == EGL_NO_CONTEXT) {
        AWLOG("eglCreateContext failed!\n");
        checkEglErrorState();
        return -1;
    }

    if (!eglMakeCurrent(mEglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, mEglContext)) {
        AWLOG("eglMakeCurrent failed!\n");
        checkEglErrorState();
        return -1;
    }

    if (checkEglErrorState())
        return -1;

    eglCreateImageKHR = (PFNEGLCREATEIMAGEKHRPROC)
                eglGetProcAddress("eglCreateImageKHR");
    if (!eglCreateImageKHR) {
        AWLOG("get eglCreateImageKHR failed\n");
        return -1;
    }

    eglDestroyImageKHR = (PFNEGLDESTROYIMAGEKHRPROC)
                eglGetProcAddress("eglDestroyImageKHR");
    if (!eglDestroyImageKHR) {
        AWLOG("get eglDestroyImageKHR failed\n");
        return -1;
    }

    glEGLImageTargetTexture2DOES = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)
                eglGetProcAddress("glEGLImageTargetTexture2DOES");
    if (!glEGLImageTargetTexture2DOES) {
        AWLOG("get glEGLImageTargetTexture2DOES failed\n");
        return -1;
    }

    eglCreateSyncKHR = (PFNEGLCREATESYNCKHRPROC)
                eglGetProcAddress("eglCreateSyncKHR");
    if (!eglCreateSyncKHR) {
        AWLOG("get eglCreateSyncKHR failed\n");
        return -1;
    }

    eglDestroySyncKHR = (PFNEGLDESTROYSYNCKHRPROC)
                eglGetProcAddress("eglDestroySyncKHR");
    if (!eglDestroySyncKHR) {
        AWLOG("get eglDestroySyncKHR\n");
        return -1;
    }
    eglClientWaitSyncKHR = (PFNEGLCLIENTWAITSYNCKHRPROC)
                eglGetProcAddress("eglClientWaitSyncKHR");
    if (!eglClientWaitSyncKHR) {
        AWLOG("get eglClientWaitSyncKHR\n");
        return -1;
    }

    return 0;
}

void Scaler2D::destroyEGL(void)
{
    destroyShaderProgram();
    eglDestroyContext(mEglDisplay, mEglContext);
}

int Scaler2D::createShader(struct Shader *shader, int type, const char *source)
{
    GLint ret;

    shader->id = glCreateShader(type);
    if (!shader->id) {
        checkGlErrorState();
        AWLOG("shader->id=%d", shader->id);
        return -1;
    }

    glShaderSource(shader->id, 1, &source, NULL);
    glCompileShader(shader->id);

    glGetShaderiv(shader->id, GL_COMPILE_STATUS, &ret);
    if (!ret) {
        char *log;

        AWLOG("Error: shader compilation failed, type:%d!\n",
                        type);
        glGetShaderiv(shader->id, GL_INFO_LOG_LENGTH, &ret);

        if (ret > 1) {
            log = (char *)malloc(ret);
            glGetShaderInfoLog(shader->id, ret, NULL, log);
            AWLOG("%s", log);
            free(log);
        }
        return -1;
    }

    return 0;
}

int Scaler2D::createShaderProgram(const char *vertex, const char *fragment)
{
    GLint ret;

    if (createShader(&mVs, GL_VERTEX_SHADER, vertex) < 0) {
        AWLOG("createShader vertex shader failed!\n");
        return -1;
    }

    if (createShader(&mFs, GL_FRAGMENT_SHADER, fragment) < 0) {
        AWLOG("createShader fragment shader failed!\n");
        return -1;
    }

    mShaderProgram = glCreateProgram();
    if (!mShaderProgram) {
        AWLOG("Error: failed to create shader_program!\n");
        return -1;
    }

    glAttachShader(mShaderProgram, mVs.id);
    glAttachShader(mShaderProgram, mFs.id);

    glLinkProgram(mShaderProgram);

    glGetProgramiv(mShaderProgram, GL_LINK_STATUS, &ret);
    if (!ret) {
        char *log;

        AWLOG("Error: shader_program linking failed!\n");
        glGetProgramiv(mShaderProgram, GL_INFO_LOG_LENGTH, &ret);

        if (ret > 1) {
            log = (char *)malloc(ret);
            glGetProgramInfoLog(mShaderProgram, ret, NULL, log);
            AWLOG("%s", log);
            free(log);
        }
        return -1;
    }
    glUseProgram(mShaderProgram);

    return 0;
}

void Scaler2D::destroyShaderProgram(void)
{
    if (mShaderProgram) {
        glDeleteProgram(mShaderProgram);
        mShaderProgram = 0;
    }

    if (mFs.id)
        glDeleteShader(mFs.id);

    if (mVs.id)
        glDeleteShader(mVs.id);
}

int Scaler2D::createTexture(EGLint dmaFd, EGLint offset,
                                 EGLint width, EGLint height, EGLint format,
                                 struct Texture *tex)
{
    int atti = 0;
    EGLint attribs0[30] = { 0 };

    attribs0[atti++] = EGL_WIDTH;
    attribs0[atti++] = width;
    attribs0[atti++] = EGL_HEIGHT;
    attribs0[atti++] = height;

    switch (format) {
    case DRM_FORMAT_R8:
        attribs0[atti++] = EGL_LINUX_DRM_FOURCC_EXT;
        attribs0[atti++] = DRM_FORMAT_R8;

        attribs0[atti++] = EGL_DMA_BUF_PLANE0_FD_EXT;
        attribs0[atti++] = dmaFd;
        attribs0[atti++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT;
        attribs0[atti++] = offset;
        attribs0[atti++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;
        attribs0[atti++] = width;
        break;
    case DRM_FORMAT_GR88:
        attribs0[atti++] = EGL_LINUX_DRM_FOURCC_EXT;
        attribs0[atti++] = DRM_FORMAT_GR88;

        attribs0[atti++] = EGL_DMA_BUF_PLANE0_FD_EXT;
        attribs0[atti++] = dmaFd;
        attribs0[atti++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT;
        attribs0[atti++] = offset;
        attribs0[atti++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;
        attribs0[atti++] = width * 2;
        break;
    default:
        AWLOG("UnSupport pixel format:0x%x\n", format);
        return -1;
    }
    attribs0[atti++] = EGL_NONE;

    tex->img = eglCreateImageKHR(mEglDisplay, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, 0, attribs0);
    if (tex->img == EGL_NO_IMAGE_KHR) {
        checkEglErrorState();
        AWLOG("eglCreateImageKHR failed\n");
        return -1;
    }


    glGenTextures(1, &tex->id);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, tex->id);

    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glEGLImageTargetTexture2DOES(GL_TEXTURE_EXTERNAL_OES, tex->img);
    if (checkEglErrorState())
        return -1;
    if (checkGlErrorState())
        return -1;

    return 0;
}

void Scaler2D::destroyTexture(const struct Texture *tex)
{
    glDeleteTextures(1, &tex->id);
    eglDestroyImageKHR(mEglDisplay, tex->img);
}

int Scaler2D::setTexture(EGLint dmaFd, EGLint offset,
                                 EGLint width, EGLint height, EGLint format)
{
    struct Texture tex;

    memset(&tex, 0, sizeof(tex));

    if (createTexture(dmaFd, offset, width, height, format, &tex) < 0) {
        AWLOG("createTexture failed\n");
        return -1;
    }

    mTex.push_back(tex);

    return 0;
}

int Scaler2D::setFBO(EGLint dmaFd, EGLint offset,
                     EGLint width, EGLint height, EGLint format)
{
    struct FBO fbo;

    memset(&fbo, 0, sizeof(fbo));

    if (createTexture(dmaFd, offset, width, height, format, &fbo.tex) < 0) {
        AWLOG("createTexture failed\n");
        return -1;
    }

    glGenFramebuffers(1, &fbo.id);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo.id);

    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_EXTERNAL_OES, fbo.tex.id, 0);
    uint32_t glStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (glStatus != GL_FRAMEBUFFER_COMPLETE) {
        AWLOG("glCheckFramebufferStatus error 0x%x Tex:%d fbo:%d\n", glStatus, fbo.tex.id, fbo.id);
        return -1;
    }

    if (checkGlErrorState())
        return -1;

    mFbo.push_back(fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return 0;
}

void Scaler2D::destroyFBO(const struct FBO *fbo)
{
    glDeleteFramebuffers(1, &fbo->id);
    destroyTexture(&fbo->tex);
}

int Scaler2D::plannerYUVChannelRenderPass(GLuint tex, GLuint fbo,
                                          unsigned int texWidth, unsigned int texHeight,
                                          unsigned int fboWidth, unsigned int fboHeight,
                                          Rect& crop, Rect& dst)
{
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);

    glViewport(0,  0, fboWidth, fboHeight);

    glDisable(GL_BLEND);
    // glClearColor(0.0, 0.0, 0.0, 0.0);
    // glClear(GL_COLOR_BUFFER_BIT);

    glUseProgram(mShaderProgram);

    float texLeft   = static_cast<float>(crop.left)   / static_cast<float>(texWidth);
    float texTop    = static_cast<float>(crop.top)    / static_cast<float>(texHeight);
    float texRight  = static_cast<float>(crop.right)  / static_cast<float>(texWidth);
    float texBottom = static_cast<float>(crop.bottom) / static_cast<float>(texHeight);

    GLfloat texVertices[] = {
        texLeft,  texBottom,
        texRight, texBottom,
        texRight, texTop,
        texLeft,  texTop,
    };


    float dstLeft   = -1 + (2.0f * static_cast<float>(dst.left))   / static_cast<float>(fboWidth);
    float dstRight  = -1 + (2.0f * static_cast<float>(dst.right))  / static_cast<float>(fboWidth);
    float dstTop    = 1 - (2.0f * (static_cast<float>(fboHeight) - static_cast<float>(dst.top)))    / static_cast<float>(fboHeight);
    float dstBottom = 1 - (2.0f * (static_cast<float>(fboHeight) - static_cast<float>(dst.bottom))) / static_cast<float>(fboHeight);

    GLfloat vertices[] = {
        dstLeft,  dstBottom, 0.0f, 1.0f,
        dstRight, dstBottom, 0.0f, 1.0f,
        dstRight, dstTop,    0.0f, 1.0f,
        dstLeft,  dstTop,    0.0f, 1.0f,
    };
    AWLOGV(  "texVertices = [%f %f\n"
            "               %f %f\n"
            "               %f %f\n"
            "               %f %f]\n",
            texVertices[0], texVertices[1],
            texVertices[2], texVertices[3],
            texVertices[4], texVertices[5],
            texVertices[6], texVertices[7]);
    AWLOGV(  "vertices = [%f %f %f %f\n"
            "            %f %f %f %f\n"
            "            %f %f %f %f\n"
            "            %f %f %f %f]\n",
            vertices[0], vertices[1], vertices[2], vertices[3],
            vertices[4], vertices[5], vertices[6], vertices[7],
            vertices[8], vertices[9], vertices[10], vertices[11],
            vertices[12], vertices[13], vertices[14], vertices[15]);

    GLint positionLoc = glGetAttribLocation(mShaderProgram, "aPosition");
    glVertexAttribPointer(positionLoc, 4, GL_FLOAT, GL_FALSE, 0, vertices);
    glEnableVertexAttribArray(positionLoc);

    GLint textureLoc = glGetAttribLocation(mShaderProgram, "aTexCoord");
    glVertexAttribPointer(textureLoc, 2, GL_FLOAT, GL_FALSE, 0, texVertices);
    glEnableVertexAttribArray(textureLoc);

    GLint vTexSamplerHandler = glGetUniformLocation(mShaderProgram, "uTexSampler");
    glUniform1i(vTexSamplerHandler, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, tex);

    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);

    if (checkGlErrorState()) {
        AWLOG("plannerYUVChannelRenderPass failed\n");
        return -1;
    }
    if (checkEglErrorState())
        return -1;

    return 0;
}

// int Scaler2D::renderPlannerYUVChannel(GraphicBuffer *gbIn, GraphicBuffer *gbOut,
//                                       unsigned int align, unsigned int channelMask)
// {
//     ANativeWindowBuffer *wbTex = gbIn->getNativeBuffer();
//     const native_handle_t* inHandle = wbTex->handle;

//     ANativeWindowBuffer *wbFbo = gbOut->getNativeBuffer();
//     const native_handle_t* outHandle = wbFbo->handle;

//     return renderPlannerYUVChannel(inHandle->data[0], ALIGN(wbTex->width, align), ALIGN(wbTex->height, align), wbTex->format,
//             outHandle->data[0], ALIGN(wbFbo->width, align), ALIGN(wbFbo->height, align), wbFbo->format, channelMask);
// }

int Scaler2D::renderPlannerYUVChannel(int fdIn, int inWidth, int inHeight, int srcFormat,
        int fdOut, int outWidth, int outHeight, int dstFormat,
        int left, int top, int right, int bottom, int outW, int outH,
        unsigned int channelMask)
{
    if (!mShaderProgram) {
        const char *vertexShaderSource =
            "attribute vec4 aPosition;                               \n"
            "attribute vec2 aTexCoord;                               \n"
            "varying vec2 vTexCoord;                                 \n"
            "void main()                                             \n"
            "{                                                       \n"
            "   vTexCoord = vec2(aTexCoord.x, aTexCoord.y);          \n"
            "   gl_Position = aPosition;                             \n"
            "}                                                       \n";
        const char *fragmentShaderSource =
            "#extension GL_OES_EGL_image_external : require          \n"
            "precision mediump float;                                \n"
            "uniform samplerExternalOES uTexSampler;                 \n"
            "varying vec2 vTexCoord;                                 \n"
            "void main()                                             \n"
            "{                                                       \n"
            "   gl_FragColor = texture2D(uTexSampler, vTexCoord);    \n"
            //"   gl_FragColor = vec4(1.0);                            \n"
            "}                                                       \n";
        if (createShaderProgram(vertexShaderSource, fragmentShaderSource) < 0) {
            AWLOG("createShaderProgram failed\n");
            return -1;
        }
    }

    int src_format = getHalPixelFormat(srcFormat);

    AWLOGV("renderPlannerYUVChannel(in %d, %d, %d, 0x%x; out %d, %d, %d, 0x%x; "
            "%d, %d, %d, %d, %d, %d, 0x%x\n",
            fdIn, inWidth, inHeight, src_format, fdOut, outWidth, outHeight, dstFormat,
            left, top, right, bottom, outW, outH, channelMask);

    EGLint texYWidth = 0, texYHeight = 0, texYOffset = 0;
    EGLint texUWidth = 0, texUHeight = 0, texUOffset = 0;
    EGLint texVWidth = 0, texVHeight = 0, texVOffset = 0;
    EGLint texUVWidth = 0, texUVHeight = 0, texUVOffset = 0;

    Rect crop(left, top, right, bottom);
    Rect dst(0, 0, outW, outH);
    Rect texYCrop(0, 0, 0, 0);
    Rect texUCrop(0, 0, 0, 0);
    Rect texVCrop(0, 0, 0, 0);
    Rect texUVCrop(0, 0, 0, 0);

    switch(src_format) {
    case HAL_PIXEL_FORMAT_YV12:
        texYWidth = inWidth;
        texYHeight = inHeight;
        texYOffset = 0;
        texYCrop = crop;

        texUWidth = inWidth / 2;
        texUHeight = inHeight / 2;
        texUOffset = inWidth * inHeight;
        texUCrop.left   = crop.left   / 2;
        texUCrop.top    = crop.top    / 2;
        texUCrop.right  = crop.right  / 2;
        texUCrop.bottom = crop.bottom / 2;

        texVWidth = inWidth / 2;
        texVHeight = inHeight / 2;
        texVOffset = texUOffset + texUWidth * texUHeight;
        texVCrop.left   = crop.left   / 2;
        texVCrop.top    = crop.top    / 2;
        texVCrop.right  = crop.right  / 2;
        texVCrop.bottom = crop.bottom / 2;

        break;
    case HAL_PIXEL_FORMAT_YCRCB_420_SP:
    case HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED:
        texYWidth = inWidth;
        texYHeight = inHeight;
        texYOffset = 0;
        texYCrop = crop;

        texUVWidth = inWidth / 2;
        texUVHeight = inHeight / 2;
        texUVOffset = inWidth * inHeight;
        texUVCrop.left   = crop.left   / 2;
        texUVCrop.top    = crop.top    / 2;
        texUVCrop.right  = crop.right  / 2;
        texUVCrop.bottom = crop.bottom / 2;

        break;
    default:
        AWLOG("Unsupport hal pixel format:0x%x\n", src_format);
        return -1;
    }

    EGLint fboYWidth = 0, fboYHeight = 0, fboYOffset = 0;
    EGLint fboUWidth = 0, fboUHeight = 0, fboUOffset = 0;
    EGLint fboVWidth = 0, fboVHeight = 0, fboVOffset = 0;
    EGLint fboUVWidth = 0, fboUVHeight = 0, fboUVOffset = 0;
    Rect fboYDst(0, 0, 0, 0);
    Rect fboUDst(0, 0, 0, 0);
    Rect fboVDst(0, 0, 0, 0);
    Rect fboUVDst(0, 0, 0, 0);
    switch(dstFormat) {
    case HAL_PIXEL_FORMAT_YV12:
        fboYWidth = outWidth;
        fboYHeight = outHeight;
        fboYOffset = 0;
        fboYDst = dst;

        fboUWidth = outWidth / 2;
        fboUHeight = outHeight / 2;
        fboUOffset = outWidth * outHeight;
        fboUDst.left   = dst.left   / 2;
        fboUDst.top    = dst.top    / 2;
        fboUDst.right  = dst.right  / 2;
        fboUDst.bottom = dst.bottom / 2;

        fboVWidth = outWidth / 2;
        fboVHeight = outHeight / 2;
        fboVOffset = fboUOffset + fboUWidth * fboUHeight;
        fboVDst.left   = dst.left   / 2;
        fboVDst.top    = dst.top    / 2;
        fboVDst.right  = dst.right  / 2;
        fboVDst.bottom = dst.bottom / 2;

        break;
    case HAL_PIXEL_FORMAT_YCRCB_420_SP:
    case HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED:
        fboYWidth = outWidth;
        fboYHeight = outHeight;
        fboYOffset = 0;
        fboYDst = dst;

        fboUVWidth = outWidth / 2;
        fboUVHeight = outHeight / 2;
        fboUVOffset = outWidth * outHeight;
        fboUVDst.left   = dst.left   / 2;
        fboUVDst.top    = dst.top    / 2;
        fboUVDst.right  = dst.right  / 2;
        fboUVDst.bottom = dst.bottom / 2;
        break;

    default:
        AWLOG("Unsupport hal pixel format:0x%x\n", dstFormat);
        return -1;
    }



    /* (1)Set texture and fbo for each channel.
     *    One Channel is reponsible to one texture and one fbo
     */
    if (channelMask & COLOR_CHANNEL_Y) {
        if (setTexture(fdIn, texYOffset,
                       texYWidth, texYHeight,
                       DRM_FORMAT_R8) < 0) {
            AWLOG("setTexture Y failed\n");
            return -1;
        }

        if (setFBO(fdOut, fboYOffset,
                   fboYWidth, fboYHeight,
                   DRM_FORMAT_R8) < 0) {
            AWLOG("setFBO Y failed\n");
            return -1;
        }
    }

    if (channelMask & COLOR_CHANNEL_U) {
        if (setTexture(fdIn, texUOffset,
                       texUWidth, texUHeight,
                       DRM_FORMAT_R8) < 0) {
            AWLOG("setTexture U failed\n");
            return -1;
        }

        if (setFBO(fdOut, fboUOffset,
                   fboUWidth, fboUHeight,
                   DRM_FORMAT_R8) < 0) {
            AWLOG("setFBO U failed\n");
            return -1;
        }
    }

    if (channelMask & COLOR_CHANNEL_V) {
        if (setTexture(fdIn, texVOffset,
                       texVWidth, texVHeight,
                       DRM_FORMAT_R8) < 0) {
            AWLOG("setTexture V failed\n");
            return -1;
        }

        if (setFBO(fdOut, fboVOffset,
                   fboVWidth, fboVHeight,
                   DRM_FORMAT_R8) < 0) {
            AWLOG("setFBO V failed\n");
            return -1;
        }
    }

    if (channelMask & COLOR_CHANNEL_UV) {
        if (setTexture(fdIn, texUVOffset,
                       texUVWidth, texUVHeight,
                       DRM_FORMAT_GR88) < 0) {
            AWLOG("setTexture UV failed\n");
            return -1;
        }

        if (setFBO(fdOut, fboUVOffset,
                   fboUVWidth, fboUVHeight,
                   DRM_FORMAT_GR88) < 0) {
            AWLOG("setFBO UV failed\n");
            return -1;
        }
    }

    /*(2)Do render pass for each channel*/
    unsigned int index = 0;
    if (channelMask & COLOR_CHANNEL_Y) { //renderpass for Y
        if (plannerYUVChannelRenderPass(mTex[index].id, mFbo[index].id,
                texYWidth, texYHeight,
                fboYWidth, fboYHeight, texYCrop, fboYDst) < 0) {
            AWLOG("plannerYUVChannelRenderPass Y failed\n");
            return -1;
        }
        ++index;
    }
    if (channelMask & COLOR_CHANNEL_U) { //renderpass for U
        if (plannerYUVChannelRenderPass(mTex[index].id, mFbo[index].id,
                texUWidth, texUHeight,
                fboUWidth, fboUHeight, texUCrop, fboUDst) < 0) {
            AWLOG("plannerYUVChannelRenderPass U failed\n");
            return -1;
        }
        ++index;
    }
    if (channelMask & COLOR_CHANNEL_V) { //renderpass for V
        if (plannerYUVChannelRenderPass(mTex[index].id, mFbo[index].id,
                texVWidth, texVHeight,
                fboVWidth, fboVHeight, texVCrop, fboVDst) < 0) {
            AWLOG("plannerYUVChannelRenderPass V failed\n");
            return -1;
        }
        ++index;
    }
    if (channelMask & COLOR_CHANNEL_UV) { //renderpass for UV
        if (plannerYUVChannelRenderPass(mTex[index].id, mFbo[index].id,
                texUVWidth, texUVHeight,
                fboUVWidth, fboUVHeight, texUVCrop, fboUVDst) < 0) {
            AWLOG("plannerYUVChannelRenderPass UV failed\n");
            return -1;
        }
        ++index;
    }

    /*(3)Flush to render and wait for finishment*/
    glFlush(); //must flush or rendering can't be started
    glFinish();

    if (checkGlErrorState()) {
        AWLOG("glfinish error\n");
        return -1;
    }
    if (checkEglErrorState())
        return -1;

    for (const auto &tex : mTex) {
        destroyTexture(&tex);
    }
    mTex.clear();

    for (const auto &fbo : mFbo) {
        destroyFBO(&fbo);
    }
    mFbo.clear();


    return 0;
}

