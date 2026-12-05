//! Qt 5 INI values, including opaque QDataStream variants.

use std::collections::BTreeMap;
use std::io;

use serde::{Deserialize, Serialize};

#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
#[serde(tag = "kind", content = "value", rename_all = "snake_case")]
pub enum IniValue {
    String(String),
    List(Vec<String>),
    Variant(Vec<u8>),
    Invalid,
}

pub type IniMap = BTreeMap<String, IniValue>;

fn invalid(message: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, message)
}

pub fn parse(bytes: &[u8], utf8: bool) -> io::Result<IniMap> {
    let bytes = bytes.strip_prefix(&[0xef, 0xbb, 0xbf]).unwrap_or(bytes);
    let mut section = String::new();
    let mut map = IniMap::new();
    let mut pos = 0;
    while pos < bytes.len() {
        while pos < bytes.len() && bytes[pos].is_ascii_whitespace() {
            pos += 1;
        }
        let start = pos;
        let mut quoted = false;
        while pos < bytes.len() {
            match bytes[pos] {
                b'\\' if pos + 1 < bytes.len() => {
                    let escaped = bytes[pos + 1];
                    pos += 2;
                    if matches!(escaped, b'\r' | b'\n')
                        && matches!(bytes.get(pos), Some(b'\r' | b'\n'))
                        && bytes[pos] != escaped
                    {
                        pos += 1;
                    }
                    continue;
                }
                b'"' => quoted = !quoted,
                b'\n' | b'\r' if !quoted => break,
                b';' if !quoted => break,
                _ => {}
            }
            pos += 1;
        }
        let end = pos;
        while pos < bytes.len() && !matches!(bytes[pos], b'\n' | b'\r') {
            pos += 1;
        }
        let line = trim(&bytes[start..end]);
        if line.is_empty() || line[0] == b'#' {
            continue;
        }
        if line[0] == b'[' {
            if line.last() != Some(&b']') {
                return Err(invalid("invalid INI section"));
            }
            section = decode_key(trim(&line[1..line.len() - 1]))?;
            if section == "General" {
                section.clear();
            } else if section == "%General" {
                section = "General".to_owned();
            }
            continue;
        }
        let eq = line
            .iter()
            .position(|b| *b == b'=')
            .ok_or_else(|| invalid("invalid INI entry"))?;
        let key = decode_key(trim(&line[..eq]))?;
        let full_key = if section.is_empty() {
            key
        } else {
            format!("{section}/{key}")
        };
        map.insert(full_key, decode_value(trim(&line[eq + 1..]), utf8)?);
    }
    Ok(map)
}

fn trim(mut bytes: &[u8]) -> &[u8] {
    while matches!(bytes.first(), Some(b' ' | b'\t')) {
        bytes = &bytes[1..];
    }
    while matches!(bytes.last(), Some(b' ' | b'\t')) {
        bytes = &bytes[..bytes.len() - 1];
    }
    bytes
}

fn decode_key(bytes: &[u8]) -> io::Result<String> {
    let mut units = Vec::new();
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'\\' {
            units.push(b'/' as u16);
            i += 1;
        } else if bytes[i] == b'%' {
            let (offset, len) = if bytes.get(i + 1) == Some(&b'U') {
                (2, 4)
            } else {
                (1, 2)
            };
            if i + offset + len <= bytes.len() {
                if let Ok(hex) = std::str::from_utf8(&bytes[i + offset..i + offset + len]) {
                    if let Ok(value) = u16::from_str_radix(hex, 16) {
                        units.push(value);
                        i += offset + len;
                        continue;
                    }
                }
            }
            units.push(b'%' as u16);
            i += 1;
        } else {
            units.push(bytes[i] as u16);
            i += 1;
        }
    }
    String::from_utf16(&units).map_err(|_| invalid("invalid INI key"))
}

fn decode_value(bytes: &[u8], utf8: bool) -> io::Result<IniValue> {
    let mut items: Vec<Vec<u16>> = vec![Vec::new()];
    let mut quoted = false;
    let mut was_quoted = false;
    let mut i = 0;
    while i < bytes.len() {
        let b = bytes[i];
        if b == b'"' {
            quoted = !quoted;
            was_quoted = true;
            i += 1;
            if !quoted {
                while matches!(bytes.get(i), Some(b' ' | b'\t')) {
                    i += 1;
                }
            }
        } else if b == b',' && !quoted {
            if !was_quoted {
                while matches!(items.last().and_then(|v| v.last()), Some(32 | 9)) {
                    items
                        .last_mut()
                        .ok_or_else(|| invalid("invalid value"))?
                        .pop();
                }
            }
            items.push(Vec::new());
            was_quoted = false;
            i += 1;
            while matches!(bytes.get(i), Some(b' ' | b'\t')) {
                i += 1;
            }
        } else if b == b'\\' && i + 1 < bytes.len() {
            i += 1;
            let c = bytes[i];
            i += 1;
            let value = match c {
                b'a' => Some(7),
                b'b' => Some(8),
                b'f' => Some(12),
                b'n' => Some(10),
                b'r' => Some(13),
                b't' => Some(9),
                b'v' => Some(11),
                b'"' | b'\\' | b'?' | b'\'' => Some(c as u16),
                b'x' | b'0'..=b'7' => {
                    let base = if c == b'x' { 16 } else { 8 };
                    let mut value = if c == b'x' { 0 } else { (c - b'0') as u16 };
                    while let Some(digit) = bytes.get(i).and_then(|d| (*d as char).to_digit(base)) {
                        value = value.wrapping_mul(base as u16).wrapping_add(digit as u16);
                        i += 1;
                    }
                    Some(value)
                }
                b'\r' | b'\n' => {
                    if matches!(bytes.get(i), Some(b'\r' | b'\n')) && bytes[i] != c {
                        i += 1;
                    }
                    None
                }
                _ => None,
            };
            if let Some(value) = value {
                items
                    .last_mut()
                    .ok_or_else(|| invalid("invalid value"))?
                    .push(value);
            }
        } else {
            let start = i;
            while i < bytes.len() && !matches!(bytes[i], b'"' | b'\\' | b',') {
                i += 1;
            }
            if start == i {
                items
                    .last_mut()
                    .ok_or_else(|| invalid("invalid value"))?
                    .push(b as u16);
                i += 1;
            } else {
                let segment = &bytes[start..i];
                let target = items.last_mut().ok_or_else(|| invalid("invalid value"))?;
                if utf8 {
                    target.extend(String::from_utf8_lossy(segment).encode_utf16());
                } else {
                    target.extend(segment.iter().map(|byte| *byte as u16));
                }
            }
        }
    }
    if quoted {
        return Err(invalid("unterminated INI quote"));
    }
    if items.len() > 1 {
        let list = items
            .into_iter()
            .map(|v| String::from_utf16(&v).map_err(|_| invalid("invalid INI value")))
            .collect::<io::Result<Vec<_>>>()?;
        return Ok(IniValue::List(
            list.into_iter()
                .map(|s| s.strip_prefix("@@").map(|v| format!("@{v}")).unwrap_or(s))
                .collect(),
        ));
    }
    let item = items.pop().ok_or_else(|| invalid("missing INI value"))?;
    let value = String::from_utf16(&item).map_err(|_| invalid("invalid INI value"))?;
    if value == "@Invalid()" {
        return Ok(IniValue::Invalid);
    }
    if value.starts_with("@Variant(") && value.ends_with(')') {
        let payload = &item[9..item.len() - 1];
        return payload
            .iter()
            .map(|v| u8::try_from(*v).map_err(|_| invalid("invalid Qt variant")))
            .collect::<io::Result<Vec<_>>>()
            .map(IniValue::Variant);
    }
    if let Some(value) = value
        .strip_prefix("@String(")
        .and_then(|s| s.strip_suffix(')'))
    {
        return Ok(IniValue::String(value.to_owned()));
    }
    Ok(IniValue::String(
        value
            .strip_prefix("@@")
            .map(|v| format!("@{v}"))
            .unwrap_or(value),
    ))
}

pub fn write(map: &IniMap, utf8: bool) -> io::Result<Vec<u8>> {
    let mut sections: BTreeMap<String, Vec<(&str, &IniValue)>> = BTreeMap::new();
    let mut normalized_keys = std::collections::BTreeSet::new();
    for (key, value) in map {
        let key = key.strip_prefix('/').unwrap_or(key);
        if !normalized_keys.insert(key) {
            return Err(invalid("duplicate INI key after normalization"));
        }
        let (section, key) = key.split_once('/').unwrap_or(("General", key));
        sections
            .entry(encode_key(section))
            .or_default()
            .push((key, value));
    }
    let mut output = String::new();
    for (section, entries) in sections {
        output.push_str(&format!("[{section}]\n"));
        for (key, value) in entries {
            output.push_str(&encode_key(key));
            output.push('=');
            match value {
                IniValue::Invalid => output.push_str("@Invalid()"),
                IniValue::String(value) => {
                    output.push_str(&encode_string(&qt_string(value), !utf8))
                }
                IniValue::List(values) if values.is_empty() => output.push_str("@Invalid()"),
                IniValue::List(values) => output.push_str(
                    &values
                        .iter()
                        .map(|s| encode_string(&qt_string(s), !utf8))
                        .collect::<Vec<_>>()
                        .join(", "),
                ),
                IniValue::Variant(bytes) => {
                    let mut units = "@Variant(".encode_utf16().collect::<Vec<_>>();
                    units.extend(bytes.iter().map(|b| *b as u16));
                    units.push(b')' as u16);
                    output.push_str(&encode_units(&units, true));
                }
            }
            output.push('\n');
        }
        output.push('\n');
    }
    Ok(output.into_bytes())
}

fn qt_string(value: &str) -> String {
    if value.contains('\0') {
        format!("@String({value})")
    } else if value.starts_with('@') {
        format!("@{value}")
    } else {
        value.to_owned()
    }
}

fn encode_key(key: &str) -> String {
    let mut output = String::new();
    for unit in key.encode_utf16() {
        match unit {
            47 => output.push('\\'),
            48..=57 | 65..=90 | 97..=122 | 45 | 46 | 95 => {
                output.push(char::from_u32(unit as u32).unwrap_or_default())
            }
            0..=255 => output.push_str(&format!("%{unit:02X}")),
            _ => output.push_str(&format!("%U{unit:04X}")),
        }
    }
    output
}

fn encode_string(value: &str, binary: bool) -> String {
    encode_units(&value.encode_utf16().collect::<Vec<_>>(), binary)
}

fn encode_units(units: &[u16], binary: bool) -> String {
    let mut output = String::new();
    let mut escape_next = false;
    let quotes = units.iter().any(|u| matches!(*u, 59 | 44 | 61))
        || units.first() == Some(&32)
        || units.last() == Some(&32);
    if quotes {
        output.push('"');
    }
    let mut i = 0;
    while i < units.len() {
        let unit = units[i];
        if escape_next && matches!(unit, 48..=57 | 65..=70 | 97..=102) {
            output.push_str(&format!("\\x{unit:x}"));
            i += 1;
            continue;
        }
        escape_next = false;
        match unit {
            0 => {
                output.push_str("\\0");
                escape_next = true;
            }
            7 => output.push_str("\\a"),
            8 => output.push_str("\\b"),
            12 => output.push_str("\\f"),
            10 => output.push_str("\\n"),
            13 => output.push_str("\\r"),
            9 => output.push_str("\\t"),
            11 => output.push_str("\\v"),
            34 => output.push_str("\\\""),
            92 => output.push_str("\\\\"),
            1..=31 | 127..=u16::MAX if binary => {
                output.push_str(&format!("\\x{unit:x}"));
                escape_next = true;
            }
            1..=31 => {
                output.push_str(&format!("\\x{unit:x}"));
                escape_next = true;
            }
            _ => {
                let end = if (0xd800..=0xdbff).contains(&unit) && i + 1 < units.len() {
                    i + 2
                } else {
                    i + 1
                };
                output.push_str(&String::from_utf16_lossy(&units[i..end]));
                i = end;
                continue;
            }
        }
        i += 1;
    }
    if quotes {
        output.push('"');
    }
    output
}
