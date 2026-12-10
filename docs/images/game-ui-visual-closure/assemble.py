"""Assemble the Slate closure contact sheets from the native proof PNGs."""

import argparse
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


GROUPS = {
    "gameplay": [
        ("hud/player-hud.png", "Daylight HUD", 100),
        ("hud/player-hud-night.png", "Night HUD", 100),
        ("inventory/16x9.png", "Player inventory and tooltip", 100),
        ("inventory/compact-2x.png", "Compact inventory after resource reload", 200),
        ("inventory/21x9.png", "Ultrawide inventory with a held stack", 100),
        ("gallery/crafting-gallery.png", "Crafting component preview", 100),
    ],
    "sessions": [
        ("session/launch.png", "Main menu", 100),
        ("session/worlds-compact-long.png", "Local worlds with a 96-byte name", 200),
        ("session/create-world.png", "Create local world", 100),
        ("session/pause-compact-200.png", "Solo Pause", 200),
        ("session/loading.png", "Loading during world initialization", 100),
        ("session/recoverable-error.png", "Injected checkpoint failure and Retry", 100),
    ],
    "operations": [
        ("settings/settings.png", "Settings", 100),
        ("settings/settings-pending-maximized.png", "Requested and current display sizes", 100),
        ("hosted/native-menu/menu/guest-roster-ultrawide.png", "Ultrawide guest roster", 150),
        ("hosted/native-menu/menu/owner-roster.png", "Hosted owner administration", 100),
        ("hosted/native-menu/menu/owner-kick-confirmation.png", "Owner kick confirmation", 100),
        ("hud/developer-workspace.png", "Developer workspace after F1", 100),
    ],
}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("captures", type=Path, help="root containing the native proof output folders")
    parser.add_argument("output", type=Path, help="destination for the three WebP contact sheets")
    args = parser.parse_args()

    missing = [args.captures / path for frames in GROUPS.values() for path, _, _ in frames
               if not (args.captures / path).is_file()]
    if missing:
        parser.error("missing native capture files:\n" + "\n".join(map(str, missing)))

    fonts = Path(__file__).resolve().parents[3] / "ressources/fonts/source-sans-3"
    heading = ImageFont.truetype(fonts / "SourceSans3-Semibold.ttf", 29)
    caption = ImageFont.truetype(fonts / "SourceSans3-Regular.ttf", 22)
    args.output.mkdir(parents=True, exist_ok=True)

    tile_width, tile_height = 700, 400
    gap, header = 14, 58
    for name, frames in GROUPS.items():
        rows = (len(frames) + 1) // 2
        sheet = Image.new("RGB", (2 * tile_width + 3 * gap, rows * (header + tile_height + gap) + gap), "#171c1a")
        draw = ImageDraw.Draw(sheet)
        for index, (path, label, scale) in enumerate(frames):
            x = gap + (index % 2) * (tile_width + gap)
            y = gap + (index // 2) * (tile_height + header + gap)
            with Image.open(args.captures / path) as source:
                draw.text((x + 2, y - 3), label, font=heading, fill="#edefec")
                draw.text((x + 2, y + 29), f"{source.width} × {source.height} · {scale}%",
                          font=caption, fill="#b3c5bf")
                tile = source.convert("RGB")
            tile.thumbnail((tile_width, tile_height), Image.Resampling.LANCZOS)
            draw.rectangle((x, y + header, x + tile_width - 1, y + header + tile_height - 1), fill="#101412")
            sheet.paste(tile, (x + (tile_width - tile.width) // 2, y + header + (tile_height - tile.height) // 2))
        sheet.save(args.output / f"{name}.webp", lossless=True, method=6)


if __name__ == "__main__":
    main()
