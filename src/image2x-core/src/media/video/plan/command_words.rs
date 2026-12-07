// Copyright (C) 2026 AIPEAC
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

//! Interpret the command-line fields using Qt's splitCommand quoting rules.

use serde::{Deserialize, Deserializer};

#[derive(Deserialize)]
#[serde(untagged)]
enum Words {
    Text(String),
    Split(Vec<String>),
}

pub(super) fn deserialize<'de, D>(deserializer: D) -> Result<Vec<String>, D::Error>
where
    D: Deserializer<'de>,
{
    Ok(match Words::deserialize(deserializer)? {
        Words::Split(words) => words,
        Words::Text(text) => split(&text),
    })
}

fn split(text: &str) -> Vec<String> {
    // QProcess::splitCommand counts consecutive quotes, including at EOF.
    let mut words = Vec::new();
    let mut word = String::new();
    let mut quoted = false;
    let mut quotes = 0;
    for ch in text.trim().chars() {
        if ch == '"' {
            quotes += 1;
            if quotes == 3 {
                word.push('"');
                quotes = 0;
            }
            continue;
        }
        if quotes != 0 {
            if quotes == 1 {
                quoted = !quoted;
            }
            quotes = 0;
        }
        if !quoted && ch.is_whitespace() {
            if !word.is_empty() {
                words.push(std::mem::take(&mut word));
            }
        } else {
            word.push(ch);
        }
    }
    if !word.is_empty() {
        words.push(word);
    }
    words
}
