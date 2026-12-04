//! Pinned, distributable runtime archives and their required model directories.

pub struct Bundle {
    pub name: &'static str,
    pub archive: &'static str,
    pub url: &'static str,
    pub sha256: &'static str,
    pub models: &'static [&'static str],
}

pub const MODEL_ARCHIVE: &str = "w2x-models-v3.139.01-open-source.tar.gz";
pub const MODEL_URL: &str = "https://github.com/AIPBS/image2x-Extension-GUI/releases/download/open-model-set-3.139.01/w2x-models-v3.139.01-open-source.tar.gz";
pub const MODEL_SHA256: &str = "338788588bdc352cbbc9a0ca49ede2dd2ba833d8a9a54dff103708412966fae3";

pub const BUNDLES: &[Bundle] = &[
    Bundle { name: "waifu2x-ncnn-vulkan", archive: "waifu2x-ncnn-vulkan-20250915-linux.zip", url: "https://github.com/nihui/waifu2x-ncnn-vulkan/releases/download/20250915/waifu2x-ncnn-vulkan-20250915-linux.zip", sha256: "848e0fba55657d34da90b775b8139e9806dc754798b029f95e106ba8850a731f", models: &["models-cunet", "models-upconv_7_anime_style_art_rgb", "models-upconv_7_photo"] },
    Bundle { name: "srmd-ncnn-vulkan", archive: "srmd-ncnn-vulkan-20220728-ubuntu.zip", url: "https://github.com/nihui/srmd-ncnn-vulkan/releases/download/20220728/srmd-ncnn-vulkan-20220728-ubuntu.zip", sha256: "0020a65e2b4e183ce469c11734656035203cc6597bf42a1277abf0fbef610a6c", models: &["models-srmd"] },
    Bundle { name: "realsr-ncnn-vulkan", archive: "realsr-ncnn-vulkan-20220728-ubuntu.zip", url: "https://github.com/nihui/realsr-ncnn-vulkan/releases/download/20220728/realsr-ncnn-vulkan-20220728-ubuntu.zip", sha256: "6007e55c156a6b4600e569c68818836c22daeac63fdf71db068966b5425ac085", models: &["models-DF2K", "models-DF2K_JPEG"] },
    Bundle { name: "realesrgan-ncnn-vulkan", archive: "realesrgan-ncnn-vulkan-v0.2.0-ubuntu.zip", url: "https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan/releases/download/v0.2.0/realesrgan-ncnn-vulkan-v0.2.0-ubuntu.zip", sha256: "d0e8e1cf954f5cde11be4745dd912cc3774bef36f71c5b1cb8f74c4112b6e919", models: &["models"] },
    Bundle { name: "realcugan-ncnn-vulkan", archive: "realcugan-ncnn-vulkan-20220728-ubuntu.zip", url: "https://github.com/nihui/realcugan-ncnn-vulkan/releases/download/20220728/realcugan-ncnn-vulkan-20220728-ubuntu.zip", sha256: "d745174bd04c0232c89d935b74799311008fda06bea4195f61be5f0f3cc087cb", models: &["models-se", "models-pro", "models-nose"] },
    Bundle { name: "rife-ncnn-vulkan", archive: "rife-ncnn-vulkan-20221029-ubuntu.zip", url: "https://github.com/nihui/rife-ncnn-vulkan/releases/download/20221029/rife-ncnn-vulkan-20221029-ubuntu.zip", sha256: "1e2c7ee7fa7daa326542d50622f0afedc80cf6f1858bda411d16385ffa5cdf68", models: &["rife-v4.6"] },
    Bundle { name: "ifrnet-ncnn-vulkan", archive: "ifrnet-ncnn-vulkan-20220720-ubuntu.zip", url: "https://github.com/nihui/ifrnet-ncnn-vulkan/releases/download/20220720/ifrnet-ncnn-vulkan-20220720-ubuntu.zip", sha256: "9c37d4e145fd26d2b03a7d800839f7f1ba0b1324d1c32082923c6926d983281e", models: &["IFRNet_Vimeo90K"] },
    Bundle { name: "cain-ncnn-vulkan", archive: "cain-ncnn-vulkan-20220728-ubuntu.zip", url: "https://github.com/nihui/cain-ncnn-vulkan/releases/download/20220728/cain-ncnn-vulkan-20220728-ubuntu.zip", sha256: "a8e6ec971d07c43e93e599a5dd54e205514f740bb69bc6fa3c6bfc077a1b088a", models: &["cain"] },
    Bundle { name: "dain-ncnn-vulkan", archive: "dain-ncnn-vulkan-20220728-ubuntu.zip", url: "https://github.com/nihui/dain-ncnn-vulkan/releases/download/20220728/dain-ncnn-vulkan-20220728-ubuntu.zip", sha256: "60defb7d9ff614de8a4e78ee951a8769dac455b00a9bc09f506df665d9302b89", models: &["best"] },
];
