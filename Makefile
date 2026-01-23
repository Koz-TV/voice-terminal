.PHONY: help server firmware flash monitor

help:
	@echo "Targets:"
	@echo "  server        Run self-host server (docker compose)"
	@echo "  firmware      Build firmware (ESP-IDF)"
	@echo "  flash PORT=?  Flash firmware to device"
	@echo "  monitor PORT=? Monitor serial output"

server:
	cd server && docker compose up --build

firmware:
	cd firmware && idf.py build

flash:
	cd firmware && idf.py -p $${PORT:-/dev/cu.usbmodemXXXX} flash

monitor:
	cd firmware && idf.py -p $${PORT:-/dev/cu.usbmodemXXXX} monitor
