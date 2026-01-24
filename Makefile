.PHONY: help server firmware flash monitor

# Auto-detect USB device if PORT not specified
PORT ?= $(shell ls /dev/cu.usbmodem* 2>/dev/null | head -1)

help:
	@echo "Targets:"
	@echo "  server        Run self-host server (docker compose)"
	@echo "  firmware      Build firmware (ESP-IDF)"
	@echo "  flash         Flash firmware to device (auto-detects port)"
	@echo "  monitor       Monitor serial output (auto-detects port)"
	@echo ""
	@echo "Override port: make flash PORT=/dev/cu.usbmodem1101"

server:
	cd server && docker compose up --build

firmware:
	cd firmware && idf.py build

flash:
	@if [ -z "$(PORT)" ]; then echo "Error: No USB device found"; exit 1; fi
	@echo "Flashing to $(PORT)..."
	cd firmware && idf.py -p $(PORT) flash

monitor:
	@if [ -z "$(PORT)" ]; then echo "Error: No USB device found"; exit 1; fi
	@echo "Monitoring $(PORT)..."
	cd firmware && idf.py -p $(PORT) monitor
