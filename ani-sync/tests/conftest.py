import os
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

# app.main 在导入时会用环境变量创建默认 app，这里先给一个临时库，避免在项目 data/ 下建文件。
os.environ["ANI_SYNC_TOKEN"] = "test-only"
os.environ["ANI_SYNC_DB"] = os.path.join(tempfile.mkdtemp(prefix="ani-sync-import-"), "import.db")
