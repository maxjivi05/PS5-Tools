async function main() {
  const dir = window.workingDir;
  return {
    mainText: "PS5-Tools",
    imgPath: "/fs/" + dir + "/sce_sys/icon0.png",
    onclick: async () => ({ path: dir + "/eboot.elf", cwd: dir, daemon: true })
  };
}
