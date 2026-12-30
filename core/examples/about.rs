//! Tells what an archive or a package says about itself.
fn main() {
    for path in std::env::args_os().skip(1) {
        match nc_core::archive::about(path.as_ref(), &mut || true) {
            Ok(mut about) => {
                about.paths.truncate(5);
                about.top.truncate(5);
                println!("{}: {about:#?}", path.to_string_lossy());
            }
            Err(trouble) => println!("{}: {trouble}", path.to_string_lossy()),
        }
    }
}
