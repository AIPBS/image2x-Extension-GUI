//! Owned segment staging and video output options.
use super::*;

pub(super) fn reserve_dir(parent: &Path, prefix: &str) -> Result<PathBuf, String> {
    for n in 0..10000u32 {
        let candidate = parent.join(format!("{prefix}-{n}"));
        match fs::create_dir(&candidate) {
            Ok(()) => return Ok(candidate),
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(format!("reserve video staging: {e}")),
        }
    }
    Err("unable to reserve video staging".into())
}

pub(super) fn copy_new(source: &Path, output: &Path) -> Result<(), String> {
    if !fs::symlink_metadata(source).map_err(|e| format!("video cache: {e}"))?.file_type().is_file() {
        return Err("video cached frame is not a regular file".into());
    }
    let mut input = fs::File::open(source).map_err(|e| format!("video cached frame: {e}"))?;
    let mut target = OpenOptions::new().write(true).create_new(true).open(output)
        .map_err(|e| format!("reserve video frame: {e}"))?;
    std::io::copy(&mut input, &mut target).map_err(|e| format!("copy video frame: {e}"))?;
    Ok(())
}

impl Adapter<'_> {
    pub(super) fn final_options(&self, clips: &[PathBuf]) -> Result<Vec<String>, String> {
        let bitrate = if self.job.bitrate_kbps > 0 {
            Some(format!("{}k", self.job.bitrate_kbps))
        } else {
            let first = clips.first().ok_or("no video clips to assemble")?;
            let metadata = crate::video_media::probe(&path(first)?, self.deadline, self.cancel)?;
            match metadata["video_bitrate"].as_str().filter(|value|
                value.parse::<u64>().is_ok_and(|number| number > 0)) {
                Some(value) => Some(value.to_owned()),
                None => {
                    let width = metadata["width"].as_i64().and_then(|value| i32::try_from(value).ok())
                        .ok_or("video clip width unavailable")?;
                    let height = metadata["height"].as_i64().and_then(|value| i32::try_from(value).ok())
                        .ok_or("video clip height unavailable")?;
                    let fps = metadata["avg_frame_rate"].as_str().unwrap_or("0.0").to_owned();
                    let plan = crate::video_policy::run(&crate::video_policy::VideoPolicy::Bitrate {
                        width, height, fps, interpolation_multiple: None,
                    })?;
                    plan["bitrate_kbps"].as_i64().filter(|value| *value > 0)
                        .map(|value| format!("{value}k"))
                }
            }
        };
        let mut options = Vec::new();
        if let Some(bitrate) = bitrate {
            options.extend(["-b:v".to_owned(), bitrate]);
        }
        if self.audio.is_some() {
            options.extend(self.job.audio_output_options.iter().cloned());
        }
        options.extend(self.job.output_options.iter().cloned());
        Ok(options)
    }

    pub(super) fn record_warning(&mut self, prepared: &Value) {
        if let Some(warning) = prepared["prepared"]["audio_warning"].as_str().filter(|value| !value.is_empty()) {
            if !self.audio_warning.is_empty() { self.audio_warning.push('\n'); }
            self.audio_warning.push_str(warning);
        }
    }

    pub(super) fn preserve(&mut self, original: &Path) -> Result<(), String> {
        // The cancellation registry covers this filesystem transition only;
        // it is never held while a media child or engine is running.
        let cancel = self.cancel;
        cancel.run_if_active(|| self.preserve_active(original))
    }

    fn preserve_active(&mut self, original: &Path) -> Result<(), String> {
        match fs::symlink_metadata(original) {
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(()),
            Err(e) => return Err(format!("video cache: {e}")),
            Ok(_) => {}
        }
        let parent = original.parent().ok_or("video cache parent is missing")?;
        if !fs::canonicalize(parent).map_err(|e| format!("video cache parent: {e}"))?
            .starts_with(fs::canonicalize(&self.root).map_err(|e| format!("owned video cache: {e}"))?) {
            return Err("refusing to modify an unowned video cache".into());
        }
        let was_created = self.created.contains(original);
        let history = reserve_dir(&self.root, "retained")?;
        fs::rename(original, history.join("data"))
            .map_err(|e| format!("preserve video cache: {e}; recovery directory retained at {}", history.display()))?;
        if was_created { self.created.retain(|entry| !entry.starts_with(original)); }
        if was_created { self.owned_history.insert(history); }
        else { self.retained.push(path(&history)?); }
        Ok(())
    }

    pub(super) fn options(&self, frames: &Path) -> Result<Vec<String>, String> {
        let first = fs::read_dir(frames).map_err(|e| format!("video frames: {e}"))?
            .next().ok_or("video frames are empty")?.map_err(|e| e.to_string())?.path();
        let image = png::Decoder::new(std::io::BufReader::new(fs::File::open(first).map_err(|e| e.to_string())?))
            .read_info().map_err(|e| format!("video frame: {e}"))?;
        let overscaled = self.custom.is_none() && image.info().width != self.width.saturating_mul(self.requested);
        let policy_size = match self.custom {
            Some(size) => Some(size),
            None if overscaled => Some((
                self.width.checked_mul(self.requested).ok_or("video width overflow")?,
                self.height.checked_mul(self.requested).ok_or("video height overflow")?,
            )),
            None => None,
        };
        let policy = crate::video_policy::run(&crate::video_policy::VideoPolicy::Output {
            width: i32::try_from(image.info().width).map_err(|_| "video width is too large")?,
            height: i32::try_from(image.info().height).map_err(|_| "video height is too large")?,
            fps: self.fps.clone(), interpolation_multiple: None, bitrate_kbps: self.job.bitrate_kbps,
            custom_resolution: self.custom.is_some(),
            custom_width: policy_size.map(|v| i32::try_from(v.0).map_err(|_| "video width is too large")).transpose()?.unwrap_or(0),
            custom_height: policy_size.map(|v| i32::try_from(v.1).map_err(|_| "video height is too large")).transpose()?.unwrap_or(0),
            overscaled,
            source_width: i32::try_from(self.width).map_err(|_| "video width is too large")?,
            source_height: i32::try_from(self.height).map_err(|_| "video height is too large")?,
            scale: i32::try_from(self.requested).map_err(|_| "video scale is too large")?,
            aspect: self.job.aspect.clone(),
        })?;
        let mut result: Vec<String> = policy["options"].as_array().ok_or("video output options unavailable")?
            .iter().map(|v| v.as_str().map(str::to_owned).ok_or("invalid video output option"))
            .collect::<Result<_, _>>()?;
        result.extend(self.job.output_options.iter().cloned());
        Ok(result)
    }
}
