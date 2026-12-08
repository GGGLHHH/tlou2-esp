"""composite: 把 shot.ps1 截的覆盖层贴到游戏截图上（覆盖层透明处是黑的），用来核对实际画出来的效果。
用法: python tools/composite.py [游戏图=logs/shot_raw.png] [覆盖层图=logs/shot_overlay.png] [输出=logs/verify_overlay.jpg]
"""
import sys
from PIL import Image

a = sys.argv[1:] + [None] * 3
game = Image.open(a[0] or 'logs/shot_raw.png').convert('RGB')
over = Image.open(a[1] or 'logs/shot_overlay.png').convert('RGB')
mask = over.convert('L').point(lambda v: 255 if v > 12 else 0)
if over.size == game.size:
    game.paste(over, (0, 0), mask)
out = a[2] or 'logs/verify_overlay.jpg'
game.resize((game.width // 2, game.height // 2)).save(out, quality=88)
print('覆盖层有内容的像素', mask.histogram()[255], '->', out)
