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

#pragma once

#include <ui/GraphicBuffer.h>
#include <hardware/gralloc1.h>
#include <system/graphics.h>

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>

using namespace android;

enum ColorChannel {
    COLOR_CHANNEL_Y = 0x01,
    COLOR_CHANNEL_U = 0x02,
    COLOR_CHANNEL_V = 0x04,
    COLOR_CHANNEL_UV = 0x08,
};

class Scaler2D {
public:
    Scaler2D();
    ~Scaler2D();

    // int renderPlannerYUVChannel(GraphicBuffer *gbIn, GraphicBuffer *gbOut,
    //                             unsigned int align, unsigned int channelMask);
    int renderPlannerYUVChannel(int fdIn, int inWidth, int inHeight, int srcFormat,
                                int fdOut, int outWidth, int outHeight, int dstFormat,
                                int left, int top, int right, int bottom, int outW, int outH,
                                unsigned int channelMask);
private:
    //EGL References
    EGLDisplay mEglDisplay;
    EGLContext mEglContext;
    //EGLSurface eglSurface;

    //egl/gl externsions funcs
    PFNEGLCREATESYNCKHRPROC eglCreateSyncKHR;
    PFNEGLDESTROYSYNCKHRPROC eglDestroySyncKHR;
    PFNEGLCLIENTWAITSYNCKHRPROC eglClientWaitSyncKHR;
    PFNEGLCREATEIMAGEKHRPROC eglCreateImageKHR;
    PFNEGLDESTROYIMAGEKHRPROC eglDestroyImageKHR;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC glEGLImageTargetTexture2DOES;

    struct Shader {
        GLuint id;
    } mVs,/*vertex shader*/ mFs/*fragment shader*/;
    GLuint mShaderProgram = 0;

    struct Texture {
        EGLImageKHR img;
        GLuint id;
    };
    std::vector<Texture> mTex;

    struct FBO {
        struct Texture tex;
        GLuint id;
    };
    std::vector<FBO> mFbo;

    int initEGL(void);
    void destroyEGL(void);

    int createShader(struct Shader *shader, int type, const char *source);
    int createShaderProgram(const char *vertex, const char *fragment);
    void destroyShaderProgram(void);

    int createTexture(EGLint dmaFd, EGLint offset,
                      EGLint width, EGLint height, EGLint format,
                      struct Texture *tex);
    void destroyTexture(const struct Texture *tex);
    int setTexture(EGLint dmaFd, EGLint offset,
                   EGLint width, EGLint height, EGLint format);

    int setFBO(EGLint dmaFd, EGLint offset,
               EGLint width, EGLint height, EGLint format);
    void destroyFBO(const struct FBO *fbo);

    int plannerYUVChannelRenderPass(GLuint tex, GLuint fbo,
                                    unsigned int texWidth, unsigned int texHeight,
                                    unsigned int fboWidth, unsigned int fboHeight,
                                    Rect& crop, Rect& dst);

};

