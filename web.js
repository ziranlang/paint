mergeInto(LibraryManager.library, {
  zx_paint_download__deps: ["$FS", "$UTF8ToString"],
  zx_paint_download(stemPointer) {
    if (!navigator.userActivation?.isActive) {
      return 0;
    }
    const stem = UTF8ToString(stemPointer);
    const files = [
      [".png", "image/png"],
      [".txt", "text/plain;charset=utf-8"],
      [".pdf", "application/pdf"]
    ];
    const links = [];
    try {
      for (const [extension, type] of files) {
        const filename = stem + extension;
        const link = document.createElement("a");
        link.download = filename.slice(filename.lastIndexOf("/") + 1);
        link.href = URL.createObjectURL(new Blob([FS.readFile(filename)], { type }));
        links.push(link);
      }
      for (const link of links) {
        document.body.append(link);
        link.click();
        link.remove();
      }
      return 1;
    } catch {
      return 0;
    } finally {
      setTimeout(() => {
        for (const link of links) {
          URL.revokeObjectURL(link.href);
        }
      }, 30000);
    }
  }
});
