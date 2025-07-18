package c2codec_config

import (
    "android/soong/android"
    "android/soong/cc"
    "fmt"
)

func globalDefaults(ctx android.BaseContext) ([]string) {
    var cppflags []string

    sdkVersion := ctx.AConfig().PlatformSdkVersion().FinalOrFutureInt()

    config  := ctx.Config().VendorConfig("gpu").String("public_include_file")
    cppflags = append(cppflags, "-DGPU_PUBLIC_INCLUDE=\"" + config + "\"")
    cppflags = append(cppflags, "-DCONF_USE_IOMMU")
    //cppflags = append(cppflags, "-DCONF_ARMV7_A_NEON")

    cryptolevel := ctx.AConfig().VendorConfig("widevine").String("cryptolevel")
    playreadytype := ctx.AConfig().VendorConfig("playready").String("playreadytype")
    if cryptolevel == "1" || playreadytype == "2"{
        cppflags = append(cppflags,"-DPLATFORM_SURPPORT_SECURE_OS=1")
    }

    aisr := ctx.Config().VendorConfig("npu").String("support_aisr")
    if len(aisr) > 0 && aisr != "false"{
        cppflags = append(cppflags, "-DCONF_SUPPORT_AISR")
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
    var hwvp9 = false
    var hwvp9_yv12 = false
    var di300 = false
    var p2p4k = false
    var hevcenc = false
    var disablehdr = false
    switch board {
        case "jupiter":
            cppflags = append(cppflags,"-DCONF_VP9_DEC=2")
            cppflags = append(cppflags, "-DBUFFER_CACHESIZE=20")
            hwvp9 = true
            hevcenc = true
            disablehdr = true
            hwvp9_yv12 = true

        case "saturn":
            cppflags = append(cppflags, "-DSR1080_DISP2160")
            hwvp9 = true
            di300 = true

        case "apollo":
            hwvp9 = true
            di300 = true
            p2p4k = true

        case "diana":
            hwvp9 = true
            p2p4k = true
            di300 = true

        case "earth":
            hwvp9 = true
            hwvp9_yv12 = true
        default:
    }

    if hwvp9 { cppflags = append(cppflags, "-DCONF_VP9_DEC=2") }
    if hwvp9_yv12 { cppflags = append(cppflags, "-DCONF_VP9_YV12") }
    if hevcenc { cppflags = append(cppflags, "-DCONF_HEVC_ENC") }
    if di300 { cppflags = append(cppflags, "-DCONF_DI_300_SUPPORT") }
    if p2p4k { cppflags = append(cppflags, "-DCONF_4K_P2P") }
    if disablehdr { cppflags = append(cppflags, "-DCONF_DISABLE_HDR") }

    afbc := ctx.Config().VendorConfig("aw_media").String("afbc_mode")

    if len(afbc) > 0 && afbc != "0" {
        cppflags = append(cppflags, "-DCONF_AFBC_ENABLE=" + afbc)
    }

    fmt.Printf("codec2-config: sdkVersion[%d], hwvp9[%v], hwvp9_yv12[%v], " +
               "hevcenc[%v], di300[%v], p2p4k[%v], afbc[%v], hdrdisable[%v], " +
               "aisr[%v], board[%v]\n",
                sdkVersion, hwvp9, hwvp9_yv12, hevcenc, di300, p2p4k, afbc,
                disablehdr, aisr, board)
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
