// App-side conversion only. No Vulkan hooks, shader codecs or INI interpreter here.
mod mesh;
use std::{
    ffi::{c_char, c_ulong, CStr},
    fs::{self, File},
    io::{self, BufWriter, Read, Seek, SeekFrom, Write},
    os::unix::ffi::OsStrExt,
    path::{Path, PathBuf},
    slice,
};

#[link(name = "z")]
extern "C" {
    fn crc32(crc: c_ulong, bytes: *const u8, len: u32) -> c_ulong;
}

unsafe fn path<'a>(s: *const c_char) -> &'a Path {
    Path::new(std::ffi::OsStr::from_bytes(CStr::from_ptr(s).to_bytes()))
}
fn crc(prev: u32, bytes: &[u8]) -> u32 {
    unsafe { crc32(prev as c_ulong, bytes.as_ptr(), bytes.len() as u32) as u32 }
}

pub struct Blob {
    file: BufWriter<File>,
    bytes: u64,
    crc: u32,
}
impl Blob {
    fn write(&mut self, b: &[u8]) -> io::Result<()> {
        if self.bytes + b.len() as u64 > 768 << 20 {
            return Err(io::ErrorKind::InvalidData.into());
        }
        self.file.write_all(b)?;
        self.crc = crc(self.crc, b);
        self.bytes += b.len() as u64;
        Ok(())
    }
    fn column(&mut self, b: &[u8], width: usize, offset: usize) -> io::Result<()> {
        if width == 0 {
            return self.write(b);
        }
        if offset + width > 112 || b.len() % 112 != 0 {
            return Err(io::ErrorKind::InvalidInput.into());
        }
        let mut scratch = [0u8; 16384];
        for block in b.chunks(112 * (scratch.len() / width)) {
            for (v, dst) in block.chunks_exact(112).zip(scratch.chunks_exact_mut(width)) {
                dst.copy_from_slice(&v[offset..offset + width]);
            }
            self.write(&scratch[..block.len() / 112 * width])?;
        }
        Ok(())
    }
}
#[no_mangle]
pub unsafe extern "C" fn gi_open(name: *const c_char) -> *mut Blob {
    match File::create(path(name)) {
        Ok(file) => Box::into_raw(Box::new(Blob {
            file: BufWriter::with_capacity(65536, file),
            bytes: 0,
            crc: 0,
        })),
        Err(_) => std::ptr::null_mut(),
    }
}
#[no_mangle]
pub unsafe extern "C" fn gi_write(
    blob: *mut Blob,
    b: *const u8,
    len: usize,
    width: u32,
    offset: u32,
) -> bool {
    (*blob)
        .column(
            slice::from_raw_parts(b, len),
            width as usize,
            offset as usize,
        )
        .is_ok()
}
#[no_mangle]
pub unsafe extern "C" fn gi_finish(blob: *mut Blob, close: bool) -> i64 {
    let result = if (*blob).file.flush().is_ok() {
        (*blob).crc as i64
    } else {
        -1
    };
    if close {
        drop(Box::from_raw(blob))
    }
    result
}
fn transfer(
    src: &Path,
    dst: Option<&Path>,
    blob: Option<&mut Blob>,
    start: u64,
    len: u64,
) -> io::Result<()> {
    let mut input = File::open(src)?;
    if start
        .checked_add(len)
        .filter(|n| *n <= input.metadata().map(|m| m.len()).unwrap_or(0))
        .is_none()
    {
        return Err(io::ErrorKind::UnexpectedEof.into());
    }
    input.seek(SeekFrom::Start(start))?;
    let mut section = input.take(len);
    if let Some(out) = blob {
        let mut buf = [0; 65536];
        loop {
            let n = section.read(&mut buf)?;
            if n == 0 {
                break;
            }
            out.write(&buf[..n])?;
        }
    } else {
        let mut f = File::create(dst.ok_or(io::ErrorKind::InvalidInput)?)?;
        io::copy(&mut section, &mut f)?;
        f.flush()?;
    }
    if section.limit() != 0 {
        return Err(io::ErrorKind::UnexpectedEof.into());
    }
    Ok(())
}
#[no_mangle]
pub unsafe extern "C" fn gi_transfer(
    src: *const c_char,
    dst: *const c_char,
    blob: *mut Blob,
    start: u64,
    len: u64,
) -> bool {
    transfer(
        path(src),
        if dst.is_null() { None } else { Some(path(dst)) },
        blob.as_mut(),
        start,
        len,
    )
    .is_ok()
}

// Each cache entry has up to five artifacts: fallback, original blocks,
// and one GPU image per fit mode. Only publish a fully written directory.
const FIELDS: usize = 32;
fn checksum(file: &Path, expected: u64) -> io::Result<u32> {
    let mut f = File::open(file)?;
    if f.metadata()?.len() != expected {
        return Err(io::ErrorKind::InvalidData.into());
    }
    let mut sum = 0;
    let mut buf = [0; 65536];
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 {
            return Ok(sum);
        }
        sum = crc(sum, &buf[..n]);
    }
}
fn cache(dir: &Path, publish: Option<&Path>, values: &mut [i32]) -> io::Result<()> {
    let manifest = dir.join("entry");
    let mut data = [0u8; (FIELDS + 6) * 4];
    let end = data.len() - 4;
    if publish.is_some() {
        for (dst, n) in data.chunks_exact_mut(4).zip(values.iter()) {
            dst.copy_from_slice(&n.to_le_bytes())
        }
    } else {
        File::open(&manifest)?.read_exact(&mut data)?;
        if crc(0, &data[..end]).to_le_bytes() != data[end..] {
            return Err(io::ErrorKind::InvalidData.into());
        }
        for (v, b) in values.iter_mut().zip(data.chunks_exact(4)) {
            *v = i32::from_le_bytes(b.try_into().unwrap())
        }
    }
    if values[7] <= 0 {
        return Err(io::ErrorKind::InvalidData.into());
    }
    for i in 0..5 {
        let len = values[7 + 6 * i];
        if len == 0 {
            continue;
        }
        let hash = checksum(&dir.join(i.to_string()), len as u64)?.to_le_bytes();
        let at = (FIELDS + i) * 4;
        if publish.is_none() && hash != data[at..at + 4] {
            return Err(io::ErrorKind::InvalidData.into());
        }
        data[at..at + 4].copy_from_slice(&hash);
    }
    if let Some(dest) = publish {
        let check = crc(0, &data[..end]).to_le_bytes();
        data[end..].copy_from_slice(&check);
        fs::write(manifest, data)?;
        // Caller serializes publication of the same content key.
        if dest.exists() {
            fs::remove_dir_all(dest)?
        }
        fs::rename(dir, dest)?;
    }
    Ok(())
}
#[no_mangle]
pub unsafe extern "C" fn gi_cache(
    dir: *const c_char,
    dest: *const c_char,
    values: *mut i32,
) -> bool {
    cache(
        path(dir),
        if dest.is_null() {
            None
        } else {
            Some(path(dest))
        },
        slice::from_raw_parts_mut(values, FIELDS),
    )
    .is_ok()
}
#[no_mangle]
pub unsafe extern "C" fn gi_save(dir: *const c_char, slot: u32, b: *const u8, len: usize) -> bool {
    slot < 5
        && fs::write(
            path(dir).join(slot.to_string()),
            slice::from_raw_parts(b, len),
        )
        .is_ok()
}
fn trim(root: &Path, limit: u64) -> io::Result<()> {
    let mut entries: Vec<(_, u64, PathBuf)> = Vec::new();
    let mut total = 0u64;
    for item in fs::read_dir(root)?.flatten() {
        let meta = item.metadata()?;
        if !meta.is_dir() {
            continue;
        }
        let size = fs::read_dir(item.path())?
            .flatten()
            .filter_map(|e| e.metadata().ok())
            .map(|m| m.len())
            .sum::<u64>();
        total = total.saturating_add(size);
        entries.push((meta.modified()?, size, item.path()));
    }
    entries.sort_unstable();
    for (_, size, dir) in entries {
        if total <= limit {
            break;
        }
        if fs::remove_dir_all(dir).is_ok() {
            total = total.saturating_sub(size)
        }
    }
    Ok(())
}
#[no_mangle]
pub unsafe extern "C" fn gi_trim(dir: *const c_char, limit: u64) {
    let _ = trim(path(dir), limit);
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn cache_and_blob() {
        let root = std::env::temp_dir().join(format!("gibox-test-{}", std::process::id()));
        let dir = root.join("staging");
        let dest = root.join("key");
        fs::create_dir_all(&dir).unwrap();
        let mut meta = [0; FIELDS];
        meta[7] = 9;
        fs::write(dir.join("0"), b"123456789").unwrap();
        cache(&dir, Some(&dest), &mut meta).unwrap();
        meta.fill(0);
        cache(&dest, None, &mut meta).unwrap();
        assert_eq!(meta[7], 9);
        let mut blob = Blob {
            file: BufWriter::new(File::create(root.join("blob")).unwrap()),
            bytes: 0,
            crc: 0,
        };
        transfer(&dest.join("0"), None, Some(&mut blob), 0, 9).unwrap();
        assert_eq!(blob.crc, 0xcbf43926);
        fs::write(dest.join("0"), b"123456780").unwrap();
        assert!(cache(&dest, None, &mut meta).is_err());
        trim(&root, 0).unwrap();
        assert!(!dest.exists());
        fs::remove_dir_all(root).unwrap();
    }
}
