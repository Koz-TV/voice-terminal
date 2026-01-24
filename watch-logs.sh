#!/bin/bash
# Watch device logs in real-time

LOG_FILE="/Users/m/Documents/Projects/voice-terminal/logs/device.log"

if [ ! -f "$LOG_FILE" ]; then
    echo "No log file yet. Start monitor first with:"
    echo "  ./monitor.sh"
    exit 1
fi

# Follow log file
tail -f "$LOG_FILE"
