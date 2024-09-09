package c2codec_config

import (
    "android/soong/android"
    "android/soong/cc"
    "fmt"
)

func globalDefaults(ctx android.BaseContext) ([]string) {
    var cppflags []string

    sdkVersion := ctx.AConfig().PlatformSdkVersion().FinalOrFutureInt()
    fmt.Printf("codec2-config: sdkVersion[%d]\n", sdkVersion)

    config  := ctx.Config().VendorConfig("gpu").String("public_include_file")
    cppflags = append(cppflags, "-DGPU_PUBLIC_INCLUDE=\"" + config + "\"")
    cppflags = append(cppflags, "-DCONF_USE_IOMMU")
    //cppflags = append(cppflags, "-DCONF_ARMV7_A_NEON")

    cryptolevel := ctx.AConfig().VendorConfig("widevine").String("cryptolevel")
    playreadytype := ctx.AConfig().VendorConfig("playready").String("playreadytype")
    if cryptolevel == "1" || playreadytype == "2"{
        cppflags = append(cppflags,"-DPLATFORM_SURPPORT_SECURE_OS=1")
    }

    switch sdkVersion { //after Q
        case 29:
           cppflags = append(cppflags,"-DCONF_Q_AND_NEWER")
        case 30:
           cppflags = append(cppflags,"-DCONF_R_AND_NEWER")
        case 31:
           cppflags = append(cppflags,"-DCONF_S_AND_NEWER")
    }

    board := ctx.AConfig().VendorConfig("vendor").String("board")
    switch board {
        case "jupiter":
        cppflags = append(cppflags,"-DCONF_VP9_DEC=2")
        fmt.Println("use aw hw vp9!")
        case "saturn":
        cppflags = append(cppflags,"-DCONF_VP9_DEC=2")
        fmt.Println("use aw hw vp9!")
    default:
        fmt.Println("default using software vp9 decoder")
    }

    afbc := ctx.Config().VendorConfig("aw_media").String("afbc_mode")
    if len(afbc) > 0 && afbc != "0"{
        fmt.Printf("codec2-config: media afbc mode :[%s]\n", afbc)
        cppflags = append(cppflags, "-DCONF_AFBC_ENABLE=" + afbc)
    } else {
        fmt.Printf("[%s] did not config afbc mode!\n", board)
    }

    return cppflags
}

func configDefaults(ctx android.LoadHookContext) {
    type props struct {
        Cflags []string
    }
    p := &props{}
    p.Cflags = globalDefaults(ctx)
    ctx.AppendProperties(p)
}

func configDefaultsFactory() android.Module {
    module := cc.DefaultsFactory()
    android.AddLoadHook(module, configDefaults)
    return module
}

func init() {
    android.RegisterModuleType("codec2_defaults", configDefaultsFactory)
}
