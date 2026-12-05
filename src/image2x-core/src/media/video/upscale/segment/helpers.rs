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
    if !fs::symlink_metadata(source)
        .map_err(|e| format!("video cache: {e}"))?
        .file_type()
        .is_file()
    {
        return Err("video cached frame is not a regular file".into());
    }
    let mut input = fs::File::open(source).map_err(|e| format!("video cached frame: {e}"))?;
    let mut target = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(output)
        .map_err(|e| format!("reserve video frame: {e}"))?;
    std::io::copy(&mut input, &mut target).map_err(|e| format!("copy video frame: {e}"))?;
    Ok(())
}

impl Adapter<'_> {
    pub(super) fn prepare(&self, segment: &Segment) -> Result<Value, String> {
        let workspace = self
            .cache
            .join(format!("segment-{}-{}", segment.start, segment.duration));
        let c = &self.job.conversion;
        let prepared = crate::media::video::prepare::job::run_scoped_with_source(
            &crate::media::video::prepare::job::Request {
                input_path: self.media_source.to_owned(),
                segment_enabled: true,
                segment_duration: self
                    .job
                    .segment_duration
                    .ok_or("missing segment duration")? as i32,
                timeout_ms: self.job.timeout_ms,
                settings: None,
                progress: false,
                media: Some(crate::media::video::prepare::media::MediaSettings {
                    workspace: path(&workspace)?,
                    cache_key: self.source_identity.to_owned(),
                    conversion: crate::media::video::prepare::media::Conversion {
                        enabled: c.enabled,
                        ignore_frame_rate_mode: c.ignore_frame_rate_mode,
                        video_copy: c.video_copy,
                        audio_copy: c.audio_copy,
                        video_bitrate_kbps: c.video_bitrate_kbps,
                        audio_bitrate_kbps: c.audio_bitrate_kbps,
                        extra_options: c.extra_options.clone(),
                    },
                    start_seconds: Some(
                        u32::try_from(segment.start).map_err(|_| "invalid segment start")?,
                    ),
                    duration_seconds: Some(
                        u32::try_from(segment.duration).map_err(|_| "invalid segment duration")?,
                    ),
                }),
            },
            Path::new(&self.job.source),
            self.source_digest.is_some(),
            self.deadline,
            self.cancel,
            self.progress,
        )?;
        if prepared["cache_reuse"].as_bool() != Some(self.source_digest.is_some()) {
            return Err("video segment preparation cache policy was not confirmed".into());
        }
        Ok(prepared)
    }

    fn interpolate(&self, input: &Path) -> Result<crate::engines::frame::workflow::Output, String> {
        let settings = self
            .job
            .interpolation
            .as_ref()
            .ok_or("interpolation settings unavailable")?;
        let workspace = reserve_dir(self.work, "segment-interpolation")?;
        crate::engines::frame::workflow::run(crate::engines::frame::workflow::RunRequest {
            application: self.application,
            settings,
            input,
            workspace: &workspace,
            deadline: self.deadline,
            cancel: self.cancel,
            progress: self.progress,
            reduced_threads: self.interpolation_state,
        })
        .map_err(|error| match error {
            crate::engines::frame::workflow::Error::Engine(message)
            | crate::engines::frame::workflow::Error::Fatal(message) => message,
        })
    }

    pub(super) fn interpolate_before(&mut self, input: &Path) -> Result<PathBuf, String> {
        if self
            .job
            .interpolation
            .as_ref()
            .is_some_and(|s| !s.after_scale)
        {
            let output = self.interpolate(input)?;
            self.interpolation_digits = Some(output.digits);
            Ok(output.frames)
        } else {
            Ok(input.to_path_buf())
        }
    }

    pub(super) fn interpolate_for_clip(&self, frames: &Path) -> Result<(PathBuf, u32), String> {
        if let Some(settings) = &self.job.interpolation {
            if settings.after_scale {
                let output = self.interpolate(frames)?;
                return Ok((output.frames, output.digits));
            }
            if let Some(digits) = self.interpolation_digits {
                return Ok((frames.to_path_buf(), digits));
            }
            let entry = fs::read_dir(frames)
                .map_err(|e| format!("video frames: {e}"))?
                .next()
                .ok_or("video frames are empty")?
                .map_err(|e| format!("video frame: {e}"))?;
            let name = entry.file_name();
            let stem = Path::new(&name)
                .file_stem()
                .and_then(|s| s.to_str())
                .ok_or("invalid video frame name")?;
            return Ok((
                frames.to_path_buf(),
                u32::try_from(stem.len()).map_err(|_| "video frame digits overflow")?,
            ));
        }
        Ok((frames.to_path_buf(), self.digits))
    }

    pub(super) fn output_fps(&self) -> Result<String, String> {
        match &self.job.interpolation {
            Some(settings) => crate::media::video::upscale::job::interpolated_fps(
                &self.fps,
                settings.fps_multiple,
            ),
            None => Ok(self.fps.clone()),
        }
    }

    pub(super) fn final_options(&self, clips: &[PathBuf]) -> Result<Vec<String>, String> {
        let bitrate = if self.job.bitrate_kbps > 0 {
            Some(format!("{}k", self.job.bitrate_kbps))
        } else {
            let first = clips.first().ok_or("no video clips to assemble")?;
            let metadata =
                crate::media::video::media::probe(&path(first)?, self.deadline, self.cancel)?;
            match metadata["video_bitrate"]
                .as_str()
                .filter(|value| value.parse::<u64>().is_ok_and(|number| number > 0))
            {
                Some(value) => Some(value.to_owned()),
                None => {
                    let width = metadata["width"]
                        .as_i64()
                        .and_then(|value| i32::try_from(value).ok())
                        .ok_or("video clip width unavailable")?;
                    let height = metadata["height"]
                        .as_i64()
                        .and_then(|value| i32::try_from(value).ok())
                        .ok_or("video clip height unavailable")?;
                    let fps = metadata["avg_frame_rate"]
                        .as_str()
                        .unwrap_or("0.0")
                        .to_owned();
                    let plan = crate::media::video::policy::run(
                        &crate::media::video::policy::VideoPolicy::Bitrate {
                            width,
                            height,
                            fps,
                            interpolation_multiple: None,
                        },
                    )?;
                    plan["bitrate_kbps"]
                        .as_i64()
                        .filter(|value| *value > 0)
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
        if let Some(warning) = prepared["prepared"]["audio_warning"]
            .as_str()
            .filter(|value| !value.is_empty())
        {
            if !self.audio_warning.is_empty() {
                self.audio_warning.push('\n');
            }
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
        if !fs::canonicalize(parent)
            .map_err(|e| format!("video cache parent: {e}"))?
            .starts_with(
                fs::canonicalize(&self.root).map_err(|e| format!("owned video cache: {e}"))?,
            )
        {
            return Err("refusing to modify an unowned video cache".into());
        }
        let was_created = self.created.contains(original);
        let history = reserve_dir(&self.root, "retained")?;
        fs::rename(original, history.join("data")).map_err(|e| {
            format!(
                "preserve video cache: {e}; recovery directory retained at {}",
                history.display()
            )
        })?;
        if was_created {
            self.created.retain(|entry| !entry.starts_with(original));
        }
        if was_created {
            self.owned_history.insert(history);
        } else {
            self.retained.push(path(&history)?);
        }
        Ok(())
    }

    pub(super) fn options(&self, frames: &Path) -> Result<Vec<String>, String> {
        let first = fs::read_dir(frames)
            .map_err(|e| format!("video frames: {e}"))?
            .next()
            .ok_or("video frames are empty")?
            .map_err(|e| e.to_string())?
            .path();
        let image = png::Decoder::new(std::io::BufReader::new(
            fs::File::open(first).map_err(|e| e.to_string())?,
        ))
        .read_info()
        .map_err(|e| format!("video frame: {e}"))?;
        let overscaled = self.custom.is_none()
            && image.info().width != self.width.saturating_mul(self.requested);
        let policy_size = match self.custom {
            Some(size) => Some(size),
            None if overscaled => Some((
                self.width
                    .checked_mul(self.requested)
                    .ok_or("video width overflow")?,
                self.height
                    .checked_mul(self.requested)
                    .ok_or("video height overflow")?,
            )),
            None => None,
        };
        let policy =
            crate::media::video::policy::run(&crate::media::video::policy::VideoPolicy::Output {
                width: i32::try_from(image.info().width).map_err(|_| "video width is too large")?,
                height: i32::try_from(image.info().height)
                    .map_err(|_| "video height is too large")?,
                fps: self.fps.clone(),
                interpolation_multiple: self.job.interpolation.as_ref().map(|s| s.fps_multiple),
                bitrate_kbps: self.job.bitrate_kbps,
                custom_resolution: self.custom.is_some(),
                custom_width: policy_size
                    .map(|v| i32::try_from(v.0).map_err(|_| "video width is too large"))
                    .transpose()?
                    .unwrap_or(0),
                custom_height: policy_size
                    .map(|v| i32::try_from(v.1).map_err(|_| "video height is too large"))
                    .transpose()?
                    .unwrap_or(0),
                overscaled,
                source_width: i32::try_from(self.width).map_err(|_| "video width is too large")?,
                source_height: i32::try_from(self.height)
                    .map_err(|_| "video height is too large")?,
                scale: i32::try_from(self.requested).map_err(|_| "video scale is too large")?,
                aspect: self.job.aspect.clone(),
            })?;
        let mut result: Vec<String> = policy["options"]
            .as_array()
            .ok_or("video output options unavailable")?
            .iter()
            .map(|v| {
                v.as_str()
                    .map(str::to_owned)
                    .ok_or("invalid video output option")
            })
            .collect::<Result<_, _>>()?;
        result.extend(self.job.output_options.iter().cloned());
        Ok(result)
    }
}
