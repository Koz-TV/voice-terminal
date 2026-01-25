#!/bin/bash
# Flash and monitor device - logs to file (clean) and console (colored)

LOG_FILE="/Users/m/Documents/Projects/voice-terminal/logs/device.log"

# Auto-detect USB device
PORT=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1)
if [ -z "$PORT" ]; then
    echo "Error: No USB device found at /dev/cu.usbmodem*"
    exit 1
fi

# Clear old log
> "$LOG_FILE"

# Header
echo "=== Flash and Monitor Started at $(date) ===" | tee -a "$LOG_FILE"
echo "Port: $PORT" | tee -a "$LOG_FILE"
echo "Log file: $LOG_FILE"
echo "" | tee -a "$LOG_FILE"

# Setup environment - clear old IDF env first
unset IDF_PATH IDF_PYTHON_ENV_PATH IDF_TOOLS_PATH
cd /Users/m/Documents/Projects/voice-terminal/firmware
. /Users/m/Documents/Projects/esp/esp-idf/export.sh 2>/dev/null

# Flash + Monitor with ANSI codes stripped from log file
echo "Flashing device..." | tee -a "$LOG_FILE"
idf.py -p "$PORT" flash monitor 2>&1 | while IFS= read -r line; do
    echo "$line"  # Show colored in terminal
    echo "$line" | sed 's/\x1b\[[0-9;]*m//g' >> "$LOG_FILE"  # Save clean to file
done
