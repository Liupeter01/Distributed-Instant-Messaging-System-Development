# Resources-server

## 0x00 Description

This server backs the Qt client's [file upload demo](../README.md#file-upload-demo). The [chat page](../chatting-client/chattingstackpage.cpp) opens a separate [FileTransferDialog](../chatting-client/filetransferdialog.cpp) that connects to the resource server over its own TCP socket. The demo covers uploading a file to the server and displaying progress. Chat attachments and recipient downloads are outside its scope.

### Upload sequence

1. [FileTransferThread](../chatting-client/filetransferthread.cpp) reads up to 2,048 bytes per chunk and sends a `SERVICE_FILEUPLOADREQUEST` with the Base64-encoded data, sequence number and file metadata.
2. [`SyncLogic::handlingFileUploading()`](src/SyncLogic.cpp) writes the chunk to disk and returns `SERVICE_FILEUPLOADRESPONSE` with the sequence number, cumulative byte count and end-of-file flag.
3. On a successful reply, [LogicExecutor](../chatting-client/logicexecutor.cpp) signals the dialog to update its progress bar. The worker sends the next chunk or closes the file after the final acknowledgement.

### Session writes and logout

[Session](src/Session.cpp) uses a 6-byte [header](include/buffer/MsgNode.hpp) with a 16-bit message ID and a 32-bit total frame length, including the header. The socket's I/O thread owns the `std::deque<PendingWrite>` and runs [one asynchronous write at a time](../README.md#session-writes-and-deferred-logout).

The final chunk acknowledgement marks the upload as complete. The dialog does not send a logout request to finish the transfer.

## 0x01 Requirements

## 0x03 Developer Quick Start

### Platform Support

Windows, Linux, MacOS(Intel & Apple Silicon M)

### Download Resources-server

### Compile Resources-server

### How to Execute
