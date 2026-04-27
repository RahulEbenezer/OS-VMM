# Virtual Machine Monitor (Mini Hypervisor Simulation)

This project is a small virtual machine monitor simulation built around two parts:

1. A browser-based dashboard in [index.html](index.html) that visualizes guest VMs, CPU scheduling, memory isolation, syscall activity, and event logging.
2. A lightweight Windows C backend in [vmm.c](vmm.c) that serves the frontend and exposes a tiny HTTP API for managing VM records and host resource data.

The goal of the project is to demonstrate core hypervisor concepts in an interactive way, including resource allocation, scheduling policy changes, VM lifecycle actions, and guest isolation concepts such as EPT-style memory protection.

## Features

- Interactive VM dashboard with cards for each guest VM.
- Host resource overview for CPU, RAM, and disk usage.
- Scheduler simulation with round-robin, priority-based, and fair-share display modes.
- Memory visualization showing host, hypervisor, guest, and free memory segments.
- Syscall log table that records simulated hypercall activity.
- Event log for VM lifecycle events and hypervisor messages.
- VM provisioning form for creating new guest machines from the UI.
- Windows C backend that serves the web app and provides simple JSON endpoints.

## Project Structure

- [index.html](index.html) - standalone frontend simulation with the full UI and JavaScript behavior.
- [vmm.c](vmm.c) - WinSock-based HTTP server and VM/resource management backend.
- [vmm.exe](vmm.exe) - compiled backend binary, if already built in the workspace.

## How It Works

The frontend is a self-contained simulation. It renders a host dashboard and several guest VMs, then updates their CPU, memory, and log activity on a timer. The controls in the UI let you start, stop, pause, resume, snapshot, and provision VMs. The display is intentionally visual and educational rather than an exact hardware model.

The backend stores VM records in memory and serves a minimal HTTP API over port `8080`. It can:

- create VM records,
- start and delete VMs,
- report current host resources,
- return the VM list as JSON,
- serve static files such as the frontend HTML.

## Requirements

To build and run the backend on Windows, you need:

- A C compiler that supports WinSock 2, such as Microsoft Visual C++ or MinGW-w64.
- Windows headers and libraries available in your build environment.
- A browser to open the dashboard.

## Running the Project

### Option 1: Open the frontend directly

If you only want to explore the simulation UI, open [index.html](index.html) in a browser.

### Option 2: Run the C backend and serve the app

1. Compile [vmm.c](vmm.c) into an executable.
2. Start the server.
3. Open `http://localhost:8080` in your browser.

### Example build commands

With Microsoft Visual C++ Developer Command Prompt:

```bat
cl /EHsc vmm.c ws2_32.lib
```

With MinGW-w64:

```bat
gcc vmm.c -o vmm.exe -lws2_32
```

After building, run:

```bat
vmm.exe
```

The server prints:

```text
Mini VMM backend running at http://localhost:8080
```

## Backend API

The backend uses simple HTTP routes and query parameters. All data is kept in memory while the server is running.

### Health check

- `GET /health`
- Returns `OK`

### List VMs

- `GET /api/vms`
- Returns a JSON object containing all known VM records.

### Create a VM

- `POST /api/vms?name=NAME&cpu=CPU&memory=MEMORY&priority=PRIORITY`
- Example:

```text
/api/vms?name=web-01&cpu=2&memory=2048&priority=5
```

- `cpu`, `memory`, and `priority` must be positive integers.
- The backend rejects requests when resources are not available.

### Start a VM

- `POST /api/vms/start?id=VM_ID`
- Marks the VM as running and updates scheduling state.

### Delete a VM

- `DELETE /api/vms?id=VM_ID`
- Removes the VM and releases its allocated CPU and memory.

### Host resources

- `GET /api/resources`
- Returns total, allocated, and available CPU and memory values.

### VM usage details

- `GET /api/vms/{id}/usage`
- Returns the allocated and current usage values for a specific VM.

## Notes About the Simulation

- The frontend is intentionally illustrative. It simulates scheduling and load rather than interacting with real virtual machines.
- The backend uses an in-memory store, so all VM data resets when the server stops.
- The HTML UI contains animated status changes and timer-driven events to make the hypervisor concepts easier to follow.

## Suggested Workflow

1. Start the backend.
2. Open the browser UI.
3. Provision a few VMs.
4. Switch scheduler policies to see how the display changes.
5. Watch the event log and syscall table update over time.

## Troubleshooting

- If the server fails to start, check whether port `8080` is already in use.
- If the backend does not compile, make sure `ws2_32.lib` is linked on Windows.
- If the browser cannot load the site, confirm that the executable is running and that you opened `http://localhost:8080`.

## License

No license file is included in this workspace. Add one if you want to distribute or reuse the project publicly.