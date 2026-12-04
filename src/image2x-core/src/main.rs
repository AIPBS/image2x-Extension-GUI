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
    install_components: Option<String>,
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
    #[cfg(windows)]
    if let Some(parent) = arguments.parent_pid {
        transport_windows::watch_parent(parent)?;
    }
    let socket = arguments.socket.context("missing socket")?;
    serve(&socket, &arguments.application_directory)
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
                                handle_connection(reader, stream, &application_directory)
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
) -> Result<()> {
    let reader = BufReader::new(reader);
    let mut writer = BufWriter::new(writer);
    for line in reader.lines() {
        let line = line.context("socket read failed")?;
        let response = match image2x_core::handle_line(&line, application_directory) {
            Ok(response) => response,
            Err(error) => image2x_core::error_line(&line, &error),
        };
        writer
            .write_all(response.as_bytes())
            .context("socket write failed")?;
        writer.flush().context("socket flush failed")?;
    }
    Ok(())
}
