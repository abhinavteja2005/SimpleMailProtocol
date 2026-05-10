/*
Name: Dasari Veera Venkata Abhinav Teja
Roll: 23CS10017
MiniProject2
smserver.c
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <dirent.h>

#define MAX_CLIENTS 1024
#define BUF_SIZE 2048
#define MAX_BODY 65536

#define MODE_NONE 0
#define MODE_SMTP2 1
#define MODE_SMP 2

// Server States 
#define STATE_INIT 0
#define STATE_MODE 1

// SMTP2 States
#define STATE_SMTP_FROM 2
#define STATE_SMTP_TO 3
#define STATE_SMTP_SUB 4
#define STATE_SMTP_BODY 5
#define STATE_SMTP_RECEIVING_BODY 6

// SMP states
#define STATE_SMP_AUTH 10
#define STATE_SMP_IDLE 11

struct Users {
    char name[21];
    char password[31];
    int next_mail_id;
};
struct Users users[MAX_CLIENTS];
int numUsers = 0;

// Track the state of each client
struct ClientState {
    int active;
    int mode;
    int state;
    time_t connect_time;

    // SMTP2 specifics
    char sender[256];
    char recipients[100][21];
    int num_recipients;
    char subject[256];
    char body[MAX_BODY];

    // SMP specifics
    char current_user[21];
    char nonce[9];     
    int auth_attempts;    
};

struct ClientState clients[MAX_CLIENTS];
char client_buffers[MAX_CLIENTS][BUF_SIZE];
int client_buf_len[MAX_CLIENTS] = {0};

// Global master set, as we use functions for both protocols
fd_set master_set;

// to get timestamp
void print_log(const char* msg) {
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    char time_str[30];
    strftime(time_str, sizeof(time_str)-1, "%Y-%m-%d %H:%M:%S", t);
    printf("[%s] %s\n", time_str, msg); 
}

// to check if user exists
int user_exists(const char* username) {
    for(int i = 0; i < numUsers; i++) {
        if(strcmp(users[i].name, username) == 0) return 1;
    }
    return 0;
}

// Given hash function
unsigned long djb2(const char *str) {
    unsigned long hash = 5381;
    int c;
    while ((c = *str++)) {
        hash = ((hash << 5) + hash) + c; /* hash * 33 + c */
    }
    return hash;
}

// Forward declaration for both protocols
void handle_smtp2_command(int fd, char* msg);
void handle_smp_command(int fd, char* msg);

int main(int argc, char* argv[]) {
    if(argc != 3) {
        printf("Expected format: ./smserver <port> <userfile>\n"); 
        return 0;
    }

    // Load Users from users.txt (has 5 users)
    FILE* fp = fopen(argv[2], "r");
    if(fp == NULL) {
        perror("User file doesn't exist");
        exit(1);
    }
    char readFile[60];
    while(fgets(readFile, 60, fp)) {
        if (sscanf(readFile, "%20s %30s", users[numUsers].name, users[numUsers].password) == 2) {
            users[numUsers].next_mail_id = 1;
            numUsers++;
        }
    }
    fclose(fp);

    // Create Mailbox Directories and Discover Next IDs
    mkdir("mailboxes", 0755);
    for(int i = 0; i < numUsers; i++) {
        char userdir[50];
        sprintf(userdir, "mailboxes/%s", users[i].name);
        mkdir(userdir, 0755); // Creates it if it doesn't exist

        // Find the highest existing mail ID 
        DIR *dir = opendir(userdir);
        int max_id = 0;
        
        if (dir != NULL) {
            struct dirent *ent;
            // Read every file in the directory
            while ((ent = readdir(dir)) != NULL) {
                int file_id;
                // If the filename matches the pattern "%d.txt", extract the integer
                if (sscanf(ent->d_name, "%d.txt", &file_id) == 1) {
                    if (file_id > max_id) {
                        max_id = file_id;
                    }
                }
            }
            closedir(dir);
        }
        
        // Set the next available ID so they never repeat
        users[i].next_mail_id = max_id + 1; 
    }

    char log_msg[100];
    sprintf(log_msg, "Server started on port %s. Loaded %d users.", argv[1], numUsers);
    print_log(log_msg);
    srand((unsigned int)time(NULL));

    // Socket Setup
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in server_addr;
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    // Set address
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(atoi(argv[1]));
    server_addr.sin_addr.s_addr = INADDR_ANY;

    // bind the socket and listen
    bind(listen_fd, (struct sockaddr*)&server_addr, sizeof(server_addr));
    listen(listen_fd, 5);

    // prepare for select()
    fd_set read_set;
    FD_ZERO(&master_set);
    FD_SET(listen_fd, &master_set);
    int max_fd = listen_fd;

    // initialize clients array
    memset(clients, 0, sizeof(clients));

    while (1) {

        time_t current_time = time(NULL);
        for (int i = 0; i <= max_fd; i++) {
            // If the client is active, hasn't picked a mode yet, and 30 seconds have passed
            if (clients[i].active && clients[i].mode == MODE_NONE) {
                if (difftime(current_time, clients[i].connect_time) >= 30.0) {
                    print_log("Client disconnected: 30-second mode timeout");
                    close(i);
                    FD_CLR(i, &master_set);
                    clients[i].active = 0;
                }
            }
        }

        read_set = master_set; 
        
        // Give select a 1-second timeout so it doesn't block forever
        struct timeval tv;
        tv.tv_sec = 1;
        tv.tv_usec = 0;

        // Pass &tv instead of NULL
        int activity = select(max_fd + 1, &read_set, NULL, NULL, &tv);
        
        if (activity < 0) {
            perror("select error"); 
            continue;
        }
        if (activity == 0) {
            continue; // Select timed out, loop back to check connection timeouts again
        }

        for (int fd = 0; fd <= max_fd; fd++) {
            if (FD_ISSET(fd, &read_set)) {
                if (fd == listen_fd) {
                    // NEW CONNECTION
                    struct sockaddr_in cli_addr;
                    socklen_t cli_len = sizeof(cli_addr);
                    int new_fd = accept(listen_fd, (struct sockaddr*)&cli_addr, &cli_len);

                    if (new_fd >= 0) {
                        sprintf(log_msg, "New connection from %s:%d", inet_ntoa(cli_addr.sin_addr), ntohs(cli_addr.sin_port));
                        print_log(log_msg);

                        FD_SET(new_fd, &master_set);
                        if (new_fd > max_fd) max_fd = new_fd;
                        
                        // Reset state
                        memset(&clients[new_fd], 0, sizeof(struct ClientState));
                        clients[new_fd].active = 1;
                        clients[new_fd].state = STATE_MODE;
                        clients[new_fd].connect_time = time(NULL);
                        client_buf_len[new_fd] = 0;

                        // Send Greeting 
                        char *greeting = "WELCOME SimpleMail v1.0\r\n";
                        send(new_fd, greeting, strlen(greeting), 0);
                    }
                } 
                else {
                    // EXISTING CONNECTION DATA
                    char temp_buf[512]; 
                    int bytes_read = recv(fd, temp_buf, sizeof(temp_buf) - 1, 0);
                    
                    if (bytes_read <= 0) {
                        print_log("Client disconnected");
                        close(fd);
                        FD_CLR(fd, &master_set);
                        clients[fd].active = 0;
                    } else {
                        memcpy(client_buffers[fd] + client_buf_len[fd], temp_buf, bytes_read);
                        client_buf_len[fd] += bytes_read;
                        client_buffers[fd][client_buf_len[fd]] = '\0';

                        // Process full lines ended by \r\n 
                        char *newline_ptr;
                        while ((newline_ptr = strstr(client_buffers[fd], "\r\n")) != NULL) {
                            int msg_len = newline_ptr - client_buffers[fd] + 2;
                            char msg[BUF_SIZE];
                            strncpy(msg, client_buffers[fd], msg_len - 2); // Copy without \r\n
                            msg[msg_len - 2] = '\0';
                            
                            // ROUTER
                            if (clients[fd].mode == MODE_NONE) {
                                if (strcmp(msg, "MODE SEND") == 0) {
                                    clients[fd].mode = MODE_SMTP2;
                                    clients[fd].state = STATE_SMTP_FROM;
                                    print_log("Client selected MODE SEND");
                                    send(fd, "OK\r\n", 4, 0);
                                } else if (strcmp(msg, "MODE RECV") == 0) {
                                    clients[fd].mode = MODE_SMP;
                                    clients[fd].state = STATE_SMP_AUTH;
                                    print_log("Client selected MODE RECV");
                                    send(fd, "OK\r\n", 4, 0);
                                    
                                    // Generate an 8-character alphanumeric nonce
                                    const char charset[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
                                    for (int i = 0; i < 8; i++) {
                                        clients[fd].nonce[i] = charset[rand() % (sizeof(charset) - 1)];
                                    }
                                    clients[fd].nonce[8] = '\0';
                                    
                                    // Send the challenge
                                    char auth_msg[64];
                                    sprintf(auth_msg, "AUTH REQUIRED %s\r\n", clients[fd].nonce);
                                    send(fd, auth_msg, strlen(auth_msg), 0);
                                    
                                } else {
                                    send(fd, "ERR Unknown mode\r\n", 18, 0); 
                                }
                            }
                            else if (clients[fd].mode == MODE_SMTP2) {
                                // SMTP2 mode
                                handle_smtp2_command(fd, msg);
                            } else if (clients[fd].mode == MODE_SMP) {
                                // SMP mode
                                handle_smp_command(fd, msg);   
                            }

                            // Shift buffer
                            int remaining = client_buf_len[fd] - msg_len;
                            memmove(client_buffers[fd], client_buffers[fd] + msg_len, remaining);
                            client_buf_len[fd] = remaining;
                            client_buffers[fd][client_buf_len[fd]] = '\0';
                        }
                    }
                }
            }
        }
    }
    return 0;
} 

void handle_smtp2_command(int fd, char* msg){
    // Check if valid state
    if (clients[fd].state >= STATE_SMTP_FROM && clients[fd].state <= STATE_SMTP_BODY) {
        if (strncmp(msg, "QUIT", 4) == 0) {
            send(fd, "BYE\r\n", 5, 0);
            close(fd); 
            FD_CLR(fd, &master_set); 
            clients[fd].active = 0; 
            return;
        }
        else if (strncmp(msg, "FROM ", 5) == 0) { 
            strcpy(clients[fd].sender, msg + 5);
            clients[fd].state = STATE_SMTP_TO;
            send(fd, "OK Sender accepted\r\n", 20, 0);
        } 
        else if (strncmp(msg, "TO ", 3) == 0) { 
            if (clients[fd].state < STATE_SMTP_TO || clients[fd].state >= STATE_SMTP_BODY) {
                send(fd, "ERR Bad sequence\r\n", 18, 0);
            } else {
                char target[21];
                strcpy(target, msg + 3);
                if (user_exists(target)) {
                    // Check if target is already in the recipients list
                    int is_duplicate = 0;
                    for (int i = 0; i < clients[fd].num_recipients; i++) {
                        if (strcmp(clients[fd].recipients[i], target) == 0) {
                            is_duplicate = 1;
                            break;
                        }
                    }
                    
                    // Only add if it's not a duplicate
                    if (!is_duplicate) {
                        strcpy(clients[fd].recipients[clients[fd].num_recipients++], target);
                    }
                    
                    clients[fd].state = STATE_SMTP_SUB;
                    send(fd, "OK Recipient accepted\r\n", 23, 0); 
                } else {
                    send(fd, "ERR No such user\r\n", 18, 0); 
                }
            }
        }
        else if (strncmp(msg, "SUB", 3) == 0) { 
            if (clients[fd].state < STATE_SMTP_SUB || clients[fd].num_recipients == 0) {
                send(fd, "ERR Bad sequence\r\n", 18, 0);
            } else {
                if(strlen(msg) > 4) 
                    strcpy(clients[fd].subject, msg + 4);
                else 
                    strcpy(clients[fd].subject, "(no subject)");
                clients[fd].state = STATE_SMTP_BODY;
                send(fd, "OK Subject accepted\r\n", 21, 0); 
            }
        }
        else if (strcmp(msg, "BODY") == 0) { 
            if (clients[fd].state < STATE_SMTP_BODY || clients[fd].num_recipients == 0) {
                if (clients[fd].num_recipients == 0)
                    send(fd, "ERR No valid recipients\r\n", 25, 0);
                else
                    send(fd, "ERR Bad sequence\r\n", 18, 0);
            } else {
                clients[fd].state = STATE_SMTP_RECEIVING_BODY;
                memset(clients[fd].body, 0, MAX_BODY);
                send(fd, "OK Send body, end with CRLF.CRLF\r\n", 34, 0); 
            }
        } else {
            send(fd, "ERR Unknown command\r\n", 21, 0);
        }
    }
    else if (clients[fd].state == STATE_SMTP_RECEIVING_BODY) {
        if (strcmp(msg, ".") == 0) { 
            if (clients[fd].body[0] == '\x01') {
                clients[fd].state = STATE_SMTP_FROM;
                clients[fd].num_recipients = 0;
                memset(clients[fd].body, 0, MAX_BODY);
                return;
            }
            // Generate Timestamp
            time_t now = time(NULL);
            struct tm *t = localtime(&now);
            char date_str[30];
            strftime(date_str, sizeof(date_str)-1, "%Y-%m-%d %H:%M:%S", t); 

            // Format Comma-Separated Recipients 
            char to_list[1024] = "";
            for (int i = 0; i < clients[fd].num_recipients; i++) {
                strcat(to_list, clients[fd].recipients[i]);
                if (i < clients[fd].num_recipients - 1) strcat(to_list, ", ");
            }

            // Write File for Each Recipient 
            for (int i = 0; i < clients[fd].num_recipients; i++) {
                char *recipient = clients[fd].recipients[i];

                // Find the user in the global array to get their unique ID
                int user_idx = -1;
                for(int j = 0; j < numUsers; j++) {
                    if(strcmp(users[j].name, recipient) == 0) {
                        user_idx = j;
                        break;
                    }
                }

                if (user_idx != -1) {
                    // Get ID and increment 
                    int mail_id = users[user_idx].next_mail_id++;

                    // Construct filepath: mailboxes/<user>/<id>.txt 
                    char filepath[256];
                    sprintf(filepath, "mailboxes/%s/%d.txt", recipient, mail_id);

                    // Write the strictly formatted mail file 
                    FILE *fp = fopen(filepath, "w");
                    if (fp) {
                        fprintf(fp, "From: %s\n", clients[fd].sender);
                        fprintf(fp, "To: %s\n", to_list);
                        fprintf(fp, "Subject: %s\n", clients[fd].subject);
                        fprintf(fp, "Date: %s\n", date_str);
                        fprintf(fp, "---\n"); // Blank line separates headers from body
                        fprintf(fp, "%s", clients[fd].body); // Write de-stuffed body
                        fclose(fp);
                    } else {
                        perror("Failed to write mailbox file");
                    }
                }
            }

            // Send Success Response
            char resp[50];
            sprintf(resp, "OK Delivered to %d mailboxes\r\n", clients[fd].num_recipients); 
            send(fd, resp, strlen(resp), 0);
            
            char log_msg[400];
            sprintf(log_msg, "Mail delivered from \"%s\" to %d recipients", clients[fd].sender, clients[fd].num_recipients);
            print_log(log_msg);
            
            // Reset State for next potential mail
            clients[fd].state = STATE_SMTP_FROM;
            clients[fd].num_recipients = 0;
        } else {
            // Accumulate body
            if (clients[fd].body[0] == '\x01') {
                // discard mode — do nothing, wait for dot terminator
            }else if (strlen(clients[fd].body) + strlen(msg) + 2 < MAX_BODY) {
                // De-stuffing logic 
                if (msg[0] == '.' && msg[1] == '.') 
                    strcat(clients[fd].body, msg + 1);
                else 
                    strcat(clients[fd].body, msg);
                strcat(clients[fd].body, "\n");
            } else {
                send(fd, "ERR Body too large\r\n", 20, 0); 
                clients[fd].body[0] = '\x01';
            }
        }
    }
}

void handle_smp_command(int fd, char* msg){
    // AUTHENTICATION PHASE
    if (clients[fd].state == STATE_SMP_AUTH) {
        if (strncmp(msg, "QUIT", 4) == 0) {
            send(fd, "BYE\r\n", 5, 0);
            close(fd); 
            FD_CLR(fd, &master_set); 
            clients[fd].active = 0;
            return;
        }
        else if (strncmp(msg, "AUTH ", 5) == 0) {
            char req_user[30];
            unsigned long req_hash;
            
            // Parse the command "AUTH username hash"
            if (sscanf(msg + 5, "%s %lu", req_user, &req_hash) == 2) {
                
                // Find the user to get their password
                int user_idx = -1;
                for(int i = 0; i < numUsers; i++) {
                    if (strcmp(users[i].name, req_user) == 0) {
                        user_idx = i; 
                        break;
                    }
                }
                
                if (user_idx != -1) {
                    // Concatenate password + nonce
                    char raw_str[100];
                    sprintf(raw_str, "%s%s", users[user_idx].password, clients[fd].nonce);
                    
                    // Compute expected hash
                    unsigned long expected_hash = djb2(raw_str);
                    
                    if (expected_hash == req_hash) {
                        // Success! Reset attempts just in case.
                        clients[fd].auth_attempts = 0; 
                        strcpy(clients[fd].current_user, req_user);
                        clients[fd].state = STATE_SMP_IDLE; // Move to mailbox phase
                        
                        char resp[50];
                        sprintf(resp, "OK Welcome %s\r\n", req_user);
                        send(fd, resp, strlen(resp), 0);
                        
                        char log_buf[100];
                        sprintf(log_buf, "Authentication successful for user %s", req_user);
                        print_log(log_buf);

                        char access_log[100];
                        sprintf(access_log, "User %s accessed their mailbox", req_user);
                        print_log(access_log);
                        return; // Exit the handler early on success
                    }
                }
            }
            
            // FAILURE LOGIC
            clients[fd].auth_attempts++;
            
            if (clients[fd].auth_attempts >= 3) {
                send(fd, "ERR Too many failures\r\n", 23, 0); 
                print_log("Client disconnected: Too many auth failures");
                close(fd); 
                FD_CLR(fd, &master_set); 
                clients[fd].active = 0;
            } else {
                send(fd, "ERR Authentication failed\r\n", 27, 0); 
                char log_buf[100];
                sprintf(log_buf, "Authentication failed (Attempt %d/3)", clients[fd].auth_attempts);
                print_log(log_buf);
            }
        } 
        else {
            send(fd, "ERR Unknown command\r\n", 21, 0);
        }
    }
    // MAILBOX PHASE (Authenticated)
    else if (clients[fd].state == STATE_SMP_IDLE) {
        
        // Define the path to the current user's mailbox directory
        char userdir[150];
        sprintf(userdir, "mailboxes/%s", clients[fd].current_user);

        if (strncmp(msg, "QUIT", 4) == 0) {
            send(fd, "BYE\r\n", 5, 0); 
            close(fd); 
            FD_CLR(fd, &master_set); 
            clients[fd].active = 0;
        }
        else if (strcmp(msg, "COUNT") == 0) { 
            DIR *dir = opendir(userdir);
            int count = 0;
            if (dir) {
                struct dirent *ent;
                while ((ent = readdir(dir)) != NULL) {
                    int file_id;
                    if (sscanf(ent->d_name, "%d.txt", &file_id) == 1) count++;
                }
                closedir(dir);
            }
            char resp[50];
            sprintf(resp, "OK %d\r\n", count); 
            send(fd, resp, strlen(resp), 0);
        }
        else if (strcmp(msg, "LIST") == 0) { 
            // Pass 1: Count the messages
            DIR *dir = opendir(userdir);
            int count = 0;
            if (dir) {
                struct dirent *ent;
                while ((ent = readdir(dir)) != NULL) {
                    int file_id;
                    if (sscanf(ent->d_name, "%d.txt", &file_id) == 1) count++;
                }
                rewinddir(dir); // Reset directory pointer to the beginning for Pass 2
                
                // Send the OK count messages line
                char resp[50];
                sprintf(resp, "OK %d messages\r\n", count); 
                send(fd, resp, strlen(resp), 0);

                // Pass 2: Read headers and send list data
                while ((ent = readdir(dir)) != NULL) {
                    int file_id;
                    if (sscanf(ent->d_name, "%d.txt", &file_id) == 1) {
                        char filepath[512];
                        sprintf(filepath, "%s/%s", userdir, ent->d_name);
                        FILE *fp = fopen(filepath, "r");
                        if (fp) {
                            char from[256] = "", sub[256] = "", date[256] = "";
                            char line[1024];
                            
                            // Read until we hit the blank line separating headers from body
                            while (fgets(line, sizeof(line), fp)) {
                                if (strncmp(line, "---", 3) == 0)
                                    break; 
                                
                                // Extract headers and strip trailing newlines
                                if (strncmp(line, "From: ", 6) == 0) {
                                    strcpy(from, line + 6);
                                    from[strcspn(from, "\r\n")] = '\0';
                                } else if (strncmp(line, "Subject: ", 9) == 0) {
                                    strcpy(sub, line + 9);
                                    sub[strcspn(sub, "\r\n")] = '\0';
                                } else if (strncmp(line, "Date: ", 6) == 0) {
                                    strcpy(date, line + 6);
                                    date[strcspn(date, "\r\n")] = '\0';
                                }
                            }
                            fclose(fp);
                            
                            // Send formatted tab-separated row
                            char row[1024];
                            sprintf(row, "%d\t%s\t%s\t%s\r\n", file_id, from, sub, date);
                            send(fd, row, strlen(row), 0);
                        }
                    }
                }
                closedir(dir);
            }
            // Dot-terminator indicates end of list
            send(fd, ".\r\n", 3, 0);
        }
        else if (strncmp(msg, "READ ", 5) == 0) { 
            int file_id;
            if (sscanf(msg + 5, "%d", &file_id) == 1) {
                char filepath[256];
                sprintf(filepath, "%s/%d.txt", userdir, file_id);
                
                FILE *fp = fopen(filepath, "r");
                if (fp) {
                    send(fd, "OK\r\n", 4, 0); 
                    char line[2048];
                    while (fgets(line, sizeof(line), fp)) {
                        // 1. Strip the file's native newline
                        line[strcspn(line, "\r\n")] = '\0';
                        
                        // 2. Dot-stuffing for reading
                        if (line[0] == '.') {
                            send(fd, ".", 1, 0); 
                        }
                        
                        // 3. Send over network strictly with \r\n
                        char out_buf[2050];
                        sprintf(out_buf, "%s\r\n", line);
                        send(fd, out_buf, strlen(out_buf), 0); 
                    }
                    fclose(fp);
                    send(fd, ".\r\n", 3, 0); // Dot-terminator
                    
                    char log_buf[100];
                    sprintf(log_buf, "User %s READ message %d", clients[fd].current_user, file_id);
                    print_log(log_buf);
                } else {
                    send(fd, "ERR No such message\r\n", 21, 0); 
                }
            } else {
                send(fd, "ERR Unknown command\r\n", 21, 0);
            }
        }
        else if (strncmp(msg, "DELETE ", 7) == 0) { // 
            int file_id;
            if (sscanf(msg + 7, "%d", &file_id) == 1) {
                char filepath[256];
                sprintf(filepath, "%s/%d.txt", userdir, file_id);
                
                // remove() returns 0 on success, -1 on failure
                if (remove(filepath) == 0) {
                    send(fd, "OK Deleted\r\n", 12, 0); 
                    char log_buf[100];
                    sprintf(log_buf, "User %s DELETE message %d", clients[fd].current_user, file_id);
                    print_log(log_buf);
                } else {
                    send(fd, "ERR No such message\r\n", 21, 0);
                }
            } else {
                send(fd, "ERR Unknown command\r\n", 21, 0);
            }
        }
        else {
            send(fd, "ERR Unknown command\r\n", 21, 0);
        }
    }
}