"""PyInstaller / dev entry - avoids relative-import failure in frozen exe."""
from gtx_broadcast.app import main

if __name__ == "__main__":
    main()
