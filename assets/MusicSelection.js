// Read the current Music selection only when requested from the playlist panel.
// A cloud track without a readable local file remains an unmatched playlist row.
function run() {
    const music = Application("Music")
    if (!music.running()) return "[]"
    const songs = music.selection()
    const result = []
    for (const song of songs) {
        try {
            const title = song.name()
            const artist = song.artist() || ""
            let path = ""
            try {
                const file = song.location()
                if (file) path = file.toString()
            } catch (_) {}
            if (title) result.push({title, artist, path})
        } catch (_) {}
    }
    return JSON.stringify(result)
}
