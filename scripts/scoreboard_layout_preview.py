"""Read the selected upright board frame using the offline field recognizer."""

import io

import cv2
import numpy as np
from PIL import Image

if __package__:
    from .scoreboard_digits import clock_offset, read_fields
    from .scoreboard_layout_catalog import validate_profile
else:
    from scoreboard_digits import clock_offset, read_fields
    from scoreboard_layout_catalog import validate_profile


def preview_fields(profile, image_bytes, *, include_offset=False):
    layout = validate_profile(profile)
    if not 0 < len(image_bytes) <= 16 * 1024 * 1024:
        raise ValueError("Choose a board image smaller than 16 MiB")
    with Image.open(io.BytesIO(image_bytes), formats=("PNG", "JPEG")) as image:
        if min(image.size) < 2 or max(image.size) > 8192 or image.width * image.height > 16 * 1024 * 1024:
            raise ValueError("Board image exceeds the preview dimensions")
        board = cv2.cvtColor(np.asarray(image.convert("RGB")), cv2.COLOR_RGB2BGR)
    if (board.shape[1], board.shape[0]) != layout.size:
        board = cv2.resize(board, layout.size, interpolation=cv2.INTER_LINEAR)
    offset = clock_offset(board, layout)
    fields = read_fields(board, layout, offset=offset)
    return {"fields": fields, "offset": offset} if include_offset else fields
