# CodeCollab

**A High-Performance Collaborative Code Editing System**

CodeCollab is a production-grade, multi-user real-time collaborative code editing platform built in C. It provides a robust foundation for understanding modern distributed systems, TCP/WebSocket networking, concurrent programming, and database design in a practical educational context.

---

## Overview

### What is CodeCollab?

CodeCollab is a full-stack collaborative editing system that enables multiple authenticated users to edit shared code documents in real-time. The system combines:

- **C backend** - High-performance TCP/WebSocket server (`collab_server`)
- **Web UI** - Modern browser-based client with Real-time updates
- **SQLite persistence** - Reliable data storage with ACID guarantees
- **Advanced synchronization** - Optimistic concurrency control with conflict resolution

### Real-World Applications

- Educational platforms requiring collaborative coding environments
- Technical interview platforms with real-time code sharing
- Team-based programming labs and hackathons
- Live code review and pair programming tools
- IoT/embedded system demonstrations requiring persistent sessions

---

## Core Features

### User Authentication & Sessions
- Registration and secure authentication with salted SHA-256 password hashing
- Session management with token-based authentication
- Per-user session tracking and lifecycle management

### Real-Time Collaboration
- WebSocket-based bidirectional communication over TCP
- Concurrent connections with isolated user sessions
- Real-time document updates broadcast to all connected clients
- Live user presence tracking in each document

### Document Management
- Dynamic document creation and access control
- Versioned document history with full edit tracking
- Optimistic concurrency control with version-based conflict detection
- Automatic conflict resolution with version rollback capability

### Networking & Performance
- TCP socket programming with advanced configuration
- Efficient WebSocket frame parsing and serialization (RFC 6455 compliant)
- Configurable buffer sizes for high-throughput scenarios
- TCP_NODELAY enabled for low-latency real-time updates

### Concurrency & Reliability
- Thread-per-client architecture with pthread concurrency model
- Multi-level mutex protection for shared state
- Database transaction isolation for consistency
- Graceful handling of client disconnections

### Persistent Storage
- SQLite database with WAL (Write-Ahead Logging) for reliability
- Tables: users, sessions, documents, document_versions, document_operations
- Schema-validated data persistence
- Automatic schema initialization on startup

---

## Technical Stack

| Component | Technology | Purpose |
|-----------|-----------|---------|
| **Backend** | C (C11 standard) | High-performance WebSocket server |
| **Frontend** | JavaScript + HTML5 + CSS3 | Browser-based collaborative editor |
| **Database** | SQLite 3 | Persistent session and document storage |
| **Cryptography** | OpenSSL (libcrypto) | Password hashing and security |
| **Concurrency** | POSIX pthreads | Multi-client connection handling |
| **Networking** | Berkeley sockets (TCP/WebSocket) | Inter-process communication |

---

## Project Structure
## Project Structure

```
CodeCollab/
├── src/                          # Server implementation
│   ├── server.c                 # Main server loop, client handling, command dispatch
│   ├── websocket.c              # WebSocket frame parsing/serialization (RFC 6455)
│   ├── db.c                     # SQLite database operations, schema, CRUD
│   ├── protocol.c               # Application protocol parsing
│   └── common.c                 # Utility functions, socket operations
├── include/                      # C header files
│   ├── common.h                 # Shared definitions and utilities
│   ├── websocket.h              # WebSocket protocol interface
│   ├── db.h                     # Database operations interface
│   └── protocol.h               # Protocol parsing interface
├── public/                       # Web UI assets
│   ├── index.html               # Main HTML page with layout
│   ├── app.js                   # Browser WebSocket client, UI interaction
│   └── styles.css               # Responsive styling
├── build/                        # Compiled artifacts (generated)
│   └── collab_server            # The main executable
├── Makefile                      # Build automation
└── README.md                     # This file
```

---

## Prerequisites

### System Requirements

- **Operating System**: Linux (tested on Ubuntu 20.04+, Debian 11+)
- **Compiler**: GCC 9.0+ or Clang 10.0+
- **Build Tools**: Make, standard POSIX utilities
- **CPU**: Any x86_64 or ARM-based processor (no specific requirements)
- **RAM**: Minimum 256 MB free (typically uses <50 MB in normal operation)
- **Storage**: ~10 MB for compiled binary + dependencies

### Required Dependencies

## Build
```bash
make
```

Artifacts:
- `build/collab_server`

## Run

### Using the Browser UI (Primary Client)

1. Start the server:
```bash
./build/collab_server --host 127.0.0.1 --port 8080 --db collab.db --web-root public --sndbuf 65536 --rcvbuf 65536
```

2. Open browser and navigate to the UI:
```
http://127.0.0.1:8080/
```

3. In the browser UI:
   - Register a new user account
   - Login with credentials
   - Create or open a document
   - Edit in the text area
   - Observe real-time updates across multiple browser tabs/clients
   - View conflict or error messages in the status area
