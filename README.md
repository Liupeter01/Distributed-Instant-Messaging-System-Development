# Distributed-Instant-Messaging-System-Development

## 0x00 Description

Distributed-Instant-Messaging-System-Development is a real-time chat application built using C++17, Boost ~~FFmpeg, OpenGL~~  and gRPC, featuring a distributed TCP server architecture.

### **Frontend Development:**

- Developed a chat dialog using **Qt**, using `QListWidget` for an efficient chat record list and combining `QGridLayout` and `QPainter` for customized chat bubble styling to enhance the user experience.
- Encapsulated **Qt Network** modules to support HTTP and C/S service communication.
- Implemented core features such as adding friends, friend communication, chat record and chat record status display.
- The file icon opens a separate [upload test dialog](#file-upload-demo).



**Backend Architecture Design:**

- Designed a distributed service architecture with the following components:

  - `**gateway-server**` **(Gateway Service):** Provides HTTP APIs to handle user login, registration, and authentication.
  - `**chatting-server**` **(Distributed Chatting Service):** Utilized ASIO to implement efficient TCP long connection communication.
  - `**balance-server**` **(Load Balancing Service):** Allocates chat services dynamically to achieve load balancing.
  - `**captcha-server**` **(Captcha Service):** Generates and validates captchas for enhanced security.
  - `**resources-server**` **(Distributed Resources Service):** Receives file chunks from the upload test dialog.

- Enabled inter-service communication using the **gRPC protocol**, ensuring high availability and support for reconnections.

  

**High-Performance Optimization:**

- Both [chatting-server](chatting-server/README.md) and [resources-server](resources-server/README.md) distribute TCP sessions across a pool of Boost.Asio `io_context` instances. Each context runs on one worker thread.
- Developed a **MySQL connection pool** to manage user data, friend relationships, and chat records.
- Designed a **Redis connection pool** for caching optimization.
- Built a **gRPC connection pool** to enhance distributed service access efficiency.



### File upload demo

The Qt client includes a [test dialog](chatting-client/filetransferdialog.ui) for uploading a file directly to [resources-server](resources-server/README.md). The file stays on the server. Uploading it does not create a chat message or send an attachment to the current contact.

1. Click the file icon on the [chat page](chatting-client/chattingstackpage.cpp).
2. Enter the resource server address and port in the dialog and click **connect**.
3. Click **Open File**, select a file, then click **upload**. The progress bar tracks the bytes acknowledged by the server.

**Technical Highlights:**

- Gateway service provides **stateless HTTP interfaces** and integrates load balancing functionality.
- Chat service supports **asynchronous message forwarding** with reliable TCP long connections.
- The upload demo sends one chunk at a time and waits for the server to acknowledge it before sending the next.
- Achieved support for **8k~10k+ concurrent connections** on a single server.
- Each TCP session runs at most one asynchronous write at a time and supports [deferred logout](#session-writes-and-deferred-logout).

### Session writes and deferred logout

The [chat](chatting-server/src/Session.cpp) and [resource](resources-server/src/Session.cpp) servers use the same write sequence.

1. **Post the frame.** `sendMessage()` calls `postWrite()` to build a `PendingWrite` on the caller's thread. `boost::asio::post` schedules the enqueue operation on the socket's executor. The handler captures `self` to keep the session alive and uses `mutable` so it can move the captured frame into `enqueueWrite()`.
2. **Start one write.** `enqueueWrite()` appends to a per-session `std::deque<PendingWrite>`. It calls `writeNext()` only when the queue goes from empty to nonempty. The front entry keeps the buffer alive until `async_write` completes.
3. **Advance on completion.** On success, `handle_write()` pops the completed frame and starts the next queued write, if any. Frames go out in deque order. Concurrent callers can reach the executor in either order.

**Deferred logout.** `UserManager::requestLogout()` moves the session out of the active map, registers cleanup, marks it `LogoutPending` and posts a final `SERVICE_LOGOUTRESPONSE` with `close_after_write` set. The session rejects new ordinary sends. A previously posted frame can still enter the deque ahead of the final frame, but nothing can be appended behind it.

The server closes the socket when the final write completes locally. This does not confirm that the client processed the response. An I/O error can end the session earlier and discard pending frames. See the [chat](chatting-server/README.md#0x01-session-writes-and-logout) and [resource](resources-server/README.md#session-writes-and-logout) logout paths for differences in how the servers initiate cleanup.

**Threading.** Only one worker runs each `io_context`, so the deque needs neither `tbb::concurrent_queue` nor a separate write-in-progress flag. Session state remains atomic because other threads can request logout. If multiple workers run the same context, use a single strand per session for queue operations and completion handlers.

**Queue limits.** `send_queue_size` applies to incoming work. Neither server currently caps the per-session send deque.

## 0x01 All Servers in this project

### Captcha-server

Captcha-server imported `ioredis`, `grpc-js`, `pproto-loader`, `nodemailer`, `uuidv4` libraries to the project.

#### Balance-server

Manages load balancing and server resource allocation.

### Resources-server

Stores files received from the [upload demo](#file-upload-demo) and reports progress to the client.

### Chatting-server

1. User Login`(SERVICE_LOGINSERVER)`

2. [User logout](chatting-server/README.md#0x01-session-writes-and-logout) (`SERVICE_LOGOUTSERVER`)

3. User Search For Peers`(SERVICE_SEARCHUSERNAME)`

4. Create Private Chat `Thread ID`(`SERVICE_CREATENEWPRIVATECHAT`)

5. Pull Chat Thread By Page`(SERVICE_PULLCHATTHREAD)`

6. Pull Chat Record By Page`(SERVICE_PULLCHATRECORD)`

7. User Who Initiated Friend Request `(SERVICE_FRIENDREQUESTSENDER)`

8. User Who Received Friend Request`(SERVICE_FRIENDREQUESTCONFIRM)`

9. **User** Sends Text Msg To It's Server`(SERVICE_TEXTCHATMSGREQUEST)`

10. **Server** verifies Text Msg and allocate a `Message ID` as a confirmation `(SERVICE_TEXTCHATMSGRESPONSE)`

11. **Server(It could be another server)** forwards Text Msg to target user `(SERVICE_TEXTCHATMSGICOMINGREQUEST)`

12. Client Terminal Sends Heart Beat`(SERVICE_HEARTBEAT_REQUEST)`

    

### Gateway-server

All services are using HTTP short connections, users are going to create a POST method to the gateway-server and gateway-server is going to respond to the client requests accordingly.

1. `/get_verification`

   User sends a email address to gateway-server and request to get a Email verification code(CPATCHA) request to server. server using **gRPC** protocol to communicate with NodeJS server(`captcha-server`) and create an unique **uuid** for the user. The **uuid** is going to store in a **Redis** memory database with a timeout setting, user should register the new account within the valid time or request for a new one instead.

2. `/post_registration`

   After request for a **valid CPATCHA**, user could trigger registration confirm button to post registration request to the server. Server will whether this user's identity is collision with any other user inside the system, if no collision found the info will be stored inside database. ~~however, SQL injection protection mechanism is still not available yet!~~

3. `/check_accountexists`

   After account registration, when user demands to change his/her password, we have to verifiy the account existance.

4. `/reset_password`

   After executing `/check_accountexists` process, then user could enter his/her new password info, and client terminal could send the new password info to the the server. server will do the similiar process in `/post_registration` and alter the existing data inside the database.

5. `/trylogin_server`

   please be careful, `trylogin_server` **could not login into** the real server directly. **It's a server relay!**

   The identification is similiar to `/check_accountexists` authenication process. The `gateway-server` will communicate with `balance-server` for the address of `chatting-server` by using **gRPC**, and `chatting-server` will do load-balancing and return the lowest load server info back. However, The user connection status **will not** maintained and managed by `gateway-server` and `gateway-server` doesn't care about this either, client will receive the real address of `chatting-server` and connecting to it by itself. ~~however, SQL injection protection mechanism is still not available yet!~~



## 0x02 Requirements

Ensure you have the following installed:

- **Docker** for container management

- **Redis** for caching

- **MySQL** for user and file metadata storage

- ~~**FFmpeg**~~

- ~~**OpenGL**~~

  

### 1. Basic Infrastructures

It's strongly suggested to use docker to build up those services ^_^. If you intended to pass a host directory, please use absolute path.

#### 1.1 Redis Memory Database

- Create a local volume on host machine and editing configuration files. **Please don't forget to change your password.**

  ```bash
  mkdir /absolute_path_to/conf/
  cp ./DistributedIMSystem/conf/redis.conf /absolute_path_to/conf/redis.conf
  ```
  
- Creating a `Redis` container and execute following commands.

  ```bash
  docker pull redis:7.2.4  #Pull the official docker image from Docker hub
  docker run \
      --restart always \
      -p 16379:6379 --name redis \
      --privileged=true \
      -v /absolute_path_to/conf/redis.conf:/etc/redis/redis.conf \
      -v /absolute_path_to/data:/data:rw \
      -d redis:7.2.4 redis-server /etc/redis/redis.conf \
      --appendonly yes
  ```

- Entering `Redis` container and access to command line `redis-cli`.

  ```bash
  docker exec -it redis bash  #entering redis
  redis-cli            #login redis db
  ```

  

#### 1.2 MySQL Database

- Create a local volume on host machine and editing configration files. **Please don't forget to change your password.**

  ```bash
  #if you are using windows, please download WSL2
  mkdir -p /absolute_path_to/mysql/{conf,data} 
  cp ./DistributedIMSystem/conf/mysql.cnf /absolute_path_to/conf/mysql.cnf
  ```
  
- Creating a `MySQL` container and execute following commands.

  ```bash
  docker pull mysql:8.0  #Pull the official docker image from Docker hub
  docker run --restart=on-failure:3 -d \
      -v /absolute_path_to/mysql/conf:/etc/mysql/conf.d \
      -v /absolute_path_to/data:/var/lib/mysql \
      -e MYSQL_ROOT_PASSWORD="your_password" \
      -p 3307:3306 --name "your_container_name" \
      mysql:8.0
  ```

- Entering `MySQL` container and access to `mysql` command line.

  ```bash
  docker exec -it "your_container_name" bash  #entering mysql
  mysql -uroot -p"your_password"                #login mysql db ( -u: root by default, -p password)
  ```

- Initialize `MySQL` database with following `SQL` commands to create DB and table schemas.

  ```bash
  ./DistributedIMSystem/conf/DistributedIMSystem.sql
  ```
  
  

### Servers' Configurations

Most of those basic configurations are using *.ini file, except `Captcha-server`.

#### Captcha-server**(config.json)**

#### Gateway-server**(config.ini)**

#### Balance-server**(config.ini)**

#### Chatting-server**(config.ini)**

#### Resources Server**(config.ini)**



## 0x03 Developer Quick Start

### Platform Support

Windows, Linux, MacOS(Intel & Apple Silicon M)

### Download and build Distributed-Instant-Messaging-System-Development

```bash
git clone https://github.com/Liupeter01/Distributed-Instant-Messaging-System-Development
git submodule update --init --recursive
```

### Build Distributed-Instant-Messaging-System-Development **Servers**

#### All C++ Based Server

```bash
cd Distributed-Instant-Messaging-System-Development
cmake -Bbuild -DCMAKE_BUILD_TYPE=Release -DCMAKE_INCLUDE_PATH=/usr/local/include -DCMAKE_CXX_FLAGS=-03
cmake --build build --parallel [x] --target all
```



#### Captcha Server

[Captcha-server](https://github.com/Liupeter01/captcha-server/blob/main/README.md)



### Build  Distributed-Instant-Messaging-System-Development  Client Application

[Chatting-client](https://github.com/Liupeter01/chatting-client/blob/main/README.md)



### How to Execute

#### Step1 - Activate Redis and MySQL service first

**[IMPORTANT]: you have to start those services first!!**

#### Step 2 - Execute LoadBalance-Server

```bash
.\build\debug\balance-server\LoadBalanceServer
```

#### Step3 - Start the chat server and the optional upload demo

Start `ChattingServer` for chat. Start `ResourcesServer` in a separate terminal to try the [upload demo](#file-upload-demo).

```bash
.\build\debug\chatting-server\ChattingServer
.\build\debug\resources-server\ResourcesServer
```

#### Step3 - Execute Captcha-server

```bash
cd captcha-server
npm install
node index.js
```

#### Step4 - Execute Gateway-server

```bash
.\build\debug\gateway-server\GatewayServer
```



## 0x04 Error handling

### Error 1:  SyntaxError: Unexpected token  in JSON at position 0

```bash
SyntaxError: Unexpected token  in JSON at position 0
    at JSON.parse (<anonymous>)
```

Solving
please change your encoding method to UTF-8, especially for VSCode user

Referring Url
<https://stackoverflow.com/questions/55960919/nodejs-syntaxerror-unexpected-token-in-json-at-position-0>



### Error 2:  undefined symbol upb_alloc_global

```cmake
set(protobuf_BUILD_LIBUPB OFF)
```

Referring Url
<https://github.com/grpc/grpc/issues/35794>



### Error 3:  fatal error: 'unicode/locid.h' 'unicode/ucnv.h' file not found (usually happened on MacOS)

1. Download icu 74.1

   ```bash
   git clone https://github.com/unicode-org/icu.git
   ```

2. Compile and Install

   ```bash
   git clone https://github.com/unicode-org/icu.git
   cd icu/source
   ./configure && make -j[x]
   sudo make install
   ```

3. setup cmake variable

   ```bash
   cmake -Bbuild -DCMAKE_INCLUDE_PATH=/usr/local/include
   cmake --build build --parallel x
   ```

   

Referring Url
<https://unicode-org.github.io/icu/userguide/icu4c/build.html>



### Error 4: Boringssl undefined win32

```cmake
set(OPENSSL_NO_ASM ON)
```

Referring Url
<https://github.com/grpc/grpc/issues/16376>



### Error 5:  Handling gRPC issue

```bash
CMake Error: install(EXPORT "protobuf-targets" ...) includes target "libprotobuf-lite" which requires target "absl_node_hash_map" that is not in any export set.
```



#### Mitigation

```cmake
set(ABSL_ENABLE_INSTALL ON)
```

Referring Url
 <https://github.com/protocolbuffers/protobuf/issues/12185>
 <https://github.com/protocolbuffers/protobuf/issues/12185#issuecomment-1594685860>



### Error 6:  E No address added out of total 1 resolved

you have to start the main server first and then open nodejs service



### Error 7:  /EHsc` causing compile error issue

**Add those codes in front of FetchContent** to prevent inclusion issue.

```cmake
if(MSVC)
  message(STATUS "MSVC detected, enabling /EHsc")
  set(CMAKE_CXX_FLAGS
      "${CMAKE_CXX_FLAGS} /EHsc"
      CACHE STRING "MSVC exception flag" FORCE)
  add_compile_options(/EHsc)
endif()
```



## 0x05 Showcases

### Client

#### Main page

![clioent_login](./assets/clioent_login.gif)



#### Logout

![client_logout](./assets/client_logout.gif)



#### Register page

![](./assets/register_empty.png)

![](./assets/register_with_text.png)

![](./assets/after_reg.png)



#### Search and add new contact(For Friending Request Sender)

![friend_request_sender](./assets/friend_request_sender.gif)



#### Confirm to add new friend(For Friending request receiver)

![](./assets/friend_request_receiver.gif)



#### File upload test dialog

![Selecting a file and tracking upload progress in the test dialog](./assets/file_transfer_demo.gif)



#### Same account logged in from a different location

- expired login

  ![expired_login](./assets/expired_login.gif)

- current login

  ![current_login](./assets/current_login.gif)

#### Avatar Cropper

![Avatar_Cropper](./assets/Avatar_Cropper.gif)



### Server

#### Gateway-server Initialize 

![image-20250418130235975](./assets/Gateway-server.png)

#### Gateway-server Login Status

![image-20250418132907995](./assets/Gateway-server0.png)

#### Balance-server  Initialize 

![image-20250418125916536](./assets/balance_server.png)

#### Balance-server Token Register

![image-20250418132642056](./assets/balance_server0.png)

#### Balance-server Handling other grpc servers' closing event

![image-20250418135044688](./assets/balance_server1.png)

#### Chatting-server  Initialize 

![image-20250418130138408](./assets/Chatting-server.png)

#### Chatting-server Handling Login

![image-20250419141441436](./assets/Chatting-server0.png)

#### Chatting-server Handling Logout

![image-20250418134829389](./assets/Chatting-server1.png)

#### Same account logged in from a different location

![Chatting-server2](./assets/Chatting-server2.png)

#### Resources-server Initialize 

![image-20250418130352138](./assets/Resources-server.png)

#### Captcha-server

<img src="./assets/verification.png" style="zoom: 67%;" />

<img src="./assets/result.png" style="zoom:67%;" />
