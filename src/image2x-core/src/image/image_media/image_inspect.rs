//! Still-image command supervision and metadata inspection.
use super::Context;
use crate::media::video_media::text;
use std::path::Path;

impl Context<'_> {
    pub(super) fn command(
        &self,
        program: &str,
        args: &[String],
        writes_output: bool,
    ) -> Result<String, String> {
        #[cfg(windows)]
        let program = self
            .application_directory
            .join(format!("{program}_waifu2xEX.exe"));
        #[cfg(windows)]
        let program = program
            .to_str()
            .ok_or("media executable path is not UTF-8")?;
        let (result, cleanup_confirmed) = if writes_output {
            crate::engines::frame_process::run_image_conversion(
                Path::new(program),
                args,
                &self.cwd,
                self.deadline,
                self.cancel,
            )
        } else {
            let result = crate::engines::frame_process::run(
                Path::new(program),
                args,
                &self.cwd,
                self.deadline,
                self.cancel,
            );
            let confirmed = !result.started || result.finished;
            (result, confirmed)
        };
        if !cleanup_confirmed {
            self.cleanup_unconfirmed.set(true);
            return Err(format!(
                "{program}: {}; process tree cleanup unconfirmed; output retained; {}",
                result.diagnostic, result.stderr
            ));
        }
        if !result.started
            || !result.finished
            || result.exit_code != Some(0)
            || !result.diagnostic.is_empty()
        {
            return Err(format!(
                "{program}: {} {}",
                result.diagnostic, result.stderr
            ));
        }
        if self.cancel.is_cancelled() {
            return Err("image processing cancelled".into());
        }
        Ok(result.stdout)
    }

    pub(crate) fn inspect(&self, input: &Path) -> Result<(u32, u32, bool), String> {
        let args = vec![
            "-format".into(),
            "%w %h %[channels]\\n".into(),
            format!("{}[0]", text(input)?),
        ];
        let output = self.command("identify", &args, false)?;
        let line = output.lines().next().ok_or("image metadata is empty")?;
        let mut fields = line.split_whitespace();
        let width = fields
            .next()
            .ok_or("missing image width")?
            .parse::<u32>()
            .map_err(|_| "invalid image width")?;
        let height = fields
            .next()
            .ok_or("missing image height")?
            .parse::<u32>()
            .map_err(|_| "invalid image height")?;
        let channels = fields
            .next()
            .ok_or("missing image channels")?
            .to_ascii_lowercase();
        if width == 0 || height == 0 {
            return Err("invalid image dimensions".into());
        }
        Ok((
            width,
            height,
            channels.ends_with('a') || channels.contains("alpha"),
        ))
    }
}
