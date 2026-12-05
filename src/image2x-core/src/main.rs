// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

#[cfg(unix)]
use std::fs;
use std::io::{BufRead, BufReader, BufWriter, Read, Write};
#[cfg(unix)]
use std::os::unix::{fs::PermissionsExt, net::UnixListener};
use std::path::{Path, PathBuf};
#[cfg(unix)]
use std::thread;

mod finish_disconnect;
#[cfg(windows)]
mod transport_windows;

use anyhow::{Context, Result};
use clap::Parser;

#[derive(Debug, Parser)]
#[command(name = "image2x-core", version, about = "image2x business core")]
struct Arguments {
    #[arg(long)]
    socket: Option<PathBuf>,
    #[arg(long, default_value = ".")]
    application_directory: PathBuf,
    #[arg(long)]
    app_data_directory: Option<PathBuf>,
    #[arg(long)]
    resolution_journal: Option<PathBuf>,
    #[arg(long)]
    install_components: Option<String>,
    #[arg(long)]
    install_optional_caffe: bool,
    #[arg(long)]
    finish_guard: Option<u8>,
    #[arg(long)]
    finish_gate: Option<PathBuf>,
    #[arg(long)]
    watch_ui_pipe: bool,
    #[arg(long)]
    runtime_directory: Option<PathBuf>,
    #[arg(long)]
    model_directory: Option<PathBuf>,
    #[cfg(windows)]
    #[arg(long)]
    parent_pid: Option<u32>,
}

fn main() -> Result<()> {
    let arguments = Arguments::parse();
    if arguments.install_optional_caffe {
        let runtime = arguments.runtime_directory.as_deref().context("missing runtime directory")?;
        return image2x_core::component_install::install_optional_caffe(runtime)
            .context("optional Caffe installation failed");
    }
    if let Some(action) = arguments.finish_guard {
        let gate = arguments
            .finish_gate
            .as_deref()
            .context("missing finish gate")?;
        image2x_core::finish_gate::configure(gate).context("configure finish gate")?;
        return image2x_core::finish_guard::serve(action, &arguments.application_directory)
            .context("finish guard failed");
    }
    if let Some(mode) = arguments.install_components.as_deref() {
        let runtime = arguments
            .runtime_directory
            .as_deref()
            .context("missing runtime directory")?;
        let models = arguments
            .model_directory
            .as_deref()
            .context("missing model directory")?;
        return image2x_core::component_install::install(
            &arguments.application_directory,
            runtime,
            models,
            mode,
        )
        .context("component installation failed");
    }
    image2x_core::runtime_paths::configure_flatpak(arguments.app_data_directory.as_deref())
        .context("configure runtime directories")?;
    #[cfg(target_os = "linux")]
    if let Err(error) = image2x_core::component_install::install_local_srmd(&arguments.application_directory) {
        eprintln!("Local SRMD CUDA files were not fully installed: {error}");
    }
    let socket = arguments.socket.context("missing socket")?;
    let journal = arguments.resolution_journal.unwrap_or_else(|| {
        let mut name = socket.as_os_str().to_os_string();
        name.push(".resolution-state");
        PathBuf::from(name)
    });
    if let Some(parent) = journal.parent().filter(|path| !path.as_os_str().is_empty()) {
        std::fs::create_dir_all(parent)?;
    }
    image2x_core::resolution_state::configure(&journal)
        .map_err(anyhow::Error::msg)
        .context("configure resolution journal")?;
    let mut settings_journal = journal.as_os_str().to_os_string();
    settings_journal.push(".settings-reset");
    image2x_core::settings_policy::configure(Path::new(&settings_journal))
        .context("configure settings session")?;
    let gate = arguments
        .finish_gate
        .as_deref()
        .map(Path::to_owned)
        .unwrap_or_else(|| arguments.application_directory.join(".image2x-finish-gate"));
    image2x_core::finish_gate::configure(&gate).context("configure finish gate")?;
    if arguments.watch_ui_pipe {
        watch_ui_pipe()?;
    }
    #[cfg(windows)]
    if let Some(parent) = arguments.parent_pid {
        transport_windows::watch_parent(parent)?;
    }
    serve(&socket, &arguments.application_directory)
}

fn watch_ui_pipe() -> Result<()> {
    // The GUI holds the backend's stdin pipe for its lifetime. When it closes,
    // cancel finish work; the independent guard owns child cleanup if the
    // backend itself exits before cleanup is complete.
    std::thread::Builder::new()
        .name("finish-ui-lifetime".into())
        .spawn(|| {
            let mut input = std::io::stdin();
            let mut bytes = [0u8; 64];
            loop {
                match input.read(&mut bytes) {
                    Ok(0) => break,
                    Ok(_) => {}
                    Err(error) => {
                        eprintln!("finish UI lifetime pipe failed: {error}");
                        break;
                    }
                }
            }
            if let Err(error) = image2x_core::finish_client_disconnected() {
                eprintln!("finish cancellation on disconnect failed: {error}");
            }
        })
        .context("cannot watch finish UI lifetime")?;
    Ok(())
}

#[cfg(unix)]
fn serve(socket: &Path, application_directory: &Path) -> Result<()> {
    if let Some(parent) = socket.parent() {
        fs::create_dir_all(parent)?;
    }
    if socket.exists() {
        fs::remove_file(socket)?;
    }
    let listener = UnixListener::bind(socket)?;
    fs::set_permissions(socket, fs::Permissions::from_mode(0o600))?;
    for stream in listener.incoming() {
        match stream {
            Ok(stream) => {
                let application_directory = application_directory.to_path_buf();
                // Each connection has its own thread so a second connection can
                // cancel a job while the first is executing it.
                if let Err(error) = thread::Builder::new().spawn(move || {
                    let result =
                        stream
                            .try_clone()
                            .context("socket clone failed")
                            .and_then(|reader| {
                                let watched =
                                    stream.try_clone().context("socket observer clone failed")?;
                                let observer: finish_disconnect::Observer =
                                    std::sync::Arc::new(move || {
                                        finish_disconnect::unix_peer_closed(&watched)
                                    });
                                handle_connection(reader, stream, &application_directory, observer)
                            });
                    if let Err(error) = result {
                        eprintln!("image2x-core: connection failed: {error:#}");
                    }
                }) {
                    eprintln!("image2x-core: socket worker thread creation failed: {error}");
                }
            }
            Err(error) => eprintln!("image2x-core: socket accept failed: {error}"),
        }
    }
    Ok(())
}

#[cfg(windows)]
fn serve(socket: &Path, application_directory: &Path) -> Result<()> {
    transport_windows::serve(socket, application_directory)
}

fn handle_connection(
    reader: impl Read,
    writer: impl Write,
    application_directory: &Path,
    observer: finish_disconnect::Observer,
) -> Result<()> {
    let reader = BufReader::new(reader);
    let mut writer = BufWriter::new(writer);
    for line in reader.lines() {
        let line = line.context("socket read failed")?;
        let watch = finish_disconnect::start(&line, observer.clone())
            .context("cannot monitor finish request connection")?;
        let response = match image2x_core::handle_line_with_disconnect(
            &line,
            application_directory,
            watch.as_ref().map(|watch| watch.disconnected()),
        ) {
            Ok(response) => response,
            Err(error) => image2x_core::error_line(&line, &error),
        };
        if let Some(watch) = watch {
            watch
                .stop()
                .context("finish disconnect watcher cleanup failed")?;
        }
        writer
            .write_all(response.as_bytes())
            .context("socket write failed")?;
        writer.flush().context("socket flush failed")?;
    }
    Ok(())
}
