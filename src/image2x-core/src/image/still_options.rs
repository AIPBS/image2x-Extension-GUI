//! Still-image options derived from the raw widget inputs.

/// Effective retry count: the configured retries plus the forced retries.
pub(crate) fn retry_count(engine: &str, configured: i32, forced: i32) -> Result<u32, String> {
    configured
        .checked_add(forced)
        .and_then(|value| value.checked_sub(1))
        .and_then(|value| u32::try_from(value).ok())
        .ok_or_else(|| format!("invalid {engine} retry count"))
}

/// Retry count left for one run after earlier runs of the same image.
pub(crate) fn spent_retry_count(retries: u32, spent: Option<i64>) -> u32 {
    let remaining = i64::from(retries).saturating_sub(spent.unwrap_or(0));
    u32::try_from(remaining.clamp(0, i64::from(i32::MAX))).unwrap_or(0)
}

/// Scale label embedded in output names: the custom resolution or the scale.
pub(crate) fn scale_label(scale: f64, custom: Option<[i32; 2]>) -> String {
    match custom {
        Some([width, height]) => format!("{width}x{height}"),
        None => format!("{scale}x"),
    }
}

/// GPU selection from a raw widget value; the first entry is the automatic mode.
pub(crate) fn gpu(value: Option<String>) -> Option<String> {
    value.filter(|value| !value.is_empty() && value != "auto")
}

#[cfg(test)]
mod tests {
    use super::{gpu, retry_count, scale_label, spent_retry_count};

    #[test]
    fn force_retry_arithmetic_matches_the_widgets() {
        // One configured retry and no force retry means no extra attempt.
        assert_eq!(retry_count("waifu2x-ncnn-vulkan", 0, 1), Ok(0));
        assert_eq!(retry_count("srmd-ncnn-vulkan", 2, 1), Ok(2));
        assert_eq!(retry_count("realsr-ncnn-vulkan", 2, 3), Ok(4));
        assert_eq!(retry_count("realcugan-ncnn-vulkan", 7, 1), Ok(7));
    }

    #[test]
    fn force_retry_arithmetic_rejects_out_of_range_counts() {
        assert_eq!(
            retry_count("Real-ESRGAN", 0, 0),
            Err("invalid Real-ESRGAN retry count".to_owned())
        );
        assert_eq!(
            retry_count("Anime4K", -1, 1),
            Err("invalid Anime4K retry count".to_owned())
        );
        assert_eq!(
            retry_count("Anime4K", i32::MAX, 2),
            Err("invalid Anime4K retry count".to_owned())
        );
    }

    #[test]
    fn earlier_runs_reduce_the_remaining_retries() {
        assert_eq!(spent_retry_count(4, None), 4);
        assert_eq!(spent_retry_count(4, Some(0)), 4);
        assert_eq!(spent_retry_count(4, Some(3)), 1);
        assert_eq!(spent_retry_count(4, Some(9)), 0);
        // A released force retry gives an extra retry back, as the UI does.
        assert_eq!(spent_retry_count(4, Some(-2)), 6);
    }

    #[test]
    fn scale_labels_follow_the_requested_value() {
        assert_eq!(scale_label(2.0, None), "2x");
        assert_eq!(scale_label(2.5, None), "2.5x");
        assert_eq!(scale_label(99999.0, None), "99999x");
        assert_eq!(scale_label(2.0, Some([1920, 1080])), "1920x1080");
    }

    #[test]
    fn every_still_engine_derives_the_same_retry_and_label() {
        for engine in [
            "waifu2x-ncnn-vulkan",
            "waifu2x-caffe",
            "srmd-cuda",
            "realsr-ncnn-vulkan",
            "realcugan-ncnn-vulkan",
            "anime4k",
            "waifu2x-converter",
        ] {
            assert_eq!(retry_count(engine, 3, 2), Ok(4));
            assert_eq!(scale_label(1.5, None), "1.5x");
        }
    }

    #[test]
    fn automatic_gpu_selection_has_no_device() {
        assert_eq!(gpu(None), None);
        assert_eq!(gpu(Some(String::new())), None);
        assert_eq!(gpu(Some("auto".to_owned())), None);
        assert_eq!(gpu(Some("1".to_owned())), Some("1".to_owned()));
    }
}
