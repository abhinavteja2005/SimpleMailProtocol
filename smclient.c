/*
Name: Dasari Veera Venkata Abhinav Teja
Roll: 23CS10017
MiniProject2
smclient.c
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>

// Given hash function
unsigned long djb2(const char *str) {
    unsigned long hash = 5381;
    int c;
    while ((c = *str++)) {
        hash = ((hash << 5) + hash) + c; /* hash * 33 + c */
    }
    return hash;
}

void strip_newline(char *str) {
    int len = strlen(str);
    if (len > 0 && str[len-1] == '\n') 
        str[len-1] = '\0';
}

// Helper to read exactly one line ending in \r\n
void read_line(int sockfd, char *buf) {
    int total = 0;
    while(1) {
        int n = recv(sockfd, buf + total, 1, 0);
        if(n <= 0) break;
        total += n;
        // Check for \r\n terminator [cite: 177]
        if(total >= 2 && buf[total-2] == '\r' && buf[total-1] == '\n') {
            buf[total-2] = '\0'; // strip \r\n for easier processing
            break;
        }
    }
}

// Helper to send a command and get the single line response
void send_command(int sockfd, const char *cmd, char *response) {
    send(sockfd, cmd, strlen(cmd), 0);
    read_line(sockfd, response);
}

void do_send_mail(const char* ip, int port) {
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in serv_addr;
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(port);
    inet_pton(AF_INET, ip, &serv_addr.sin_addr);

    if (connect(sockfd, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        perror("Connection failed"); return;
    }

    char resp[1024], cmd[1024], input[512];
    
    // Read greeting 
    read_line(sockfd, resp); 

    // Send Mode
    send_command(sockfd, "MODE SEND\r\n", resp);
    if(strcmp(resp, "OK") != 0) { 
        printf("Server error.\n"); 
        close(sockfd); 
        return; 
    }

    // From 
    printf("From (your name): ");
    fgets(input, sizeof(input), stdin); 
    strip_newline(input);
    sprintf(cmd, "FROM %s\r\n", input);
    send_command(sockfd, cmd, resp);

    // To 
    int valid_recipients = 0;
    while(1) {
        printf("To (recipient username, empty line to finish): ");
        fgets(input, sizeof(input), stdin); 
        strip_newline(input);
        if (strlen(input) == 0) {
            if (valid_recipients > 0) 
                break;
            else { 
                printf("-> You must provide at least one recipient.\n"); 
                continue; 
            } 
        }
        sprintf(cmd, "TO %s\r\n", input);
        send_command(sockfd, cmd, resp);
        
        if(strncmp(resp, "OK", 2) == 0) {
            printf("-> Recipient '%s' accepted.\n", input);
            valid_recipients++;
        } else {
            printf("-> Error: user '%s' does not exist on this server.\n", input); 
        }
    }

    // Subject 
    printf("Subject: ");
    fgets(input, sizeof(input), stdin); 
    strip_newline(input);
    sprintf(cmd, "SUB %s\r\n", input);
    send_command(sockfd, cmd, resp);

    // Body 
    send_command(sockfd, "BODY\r\n", resp);
    printf("Body (type '.' on a line by itself to finish):\n");
    
    while(fgets(input, sizeof(input), stdin)) {
        if(strcmp(input, ".\n") == 0) {
            send_command(sockfd, ".\r\n", resp); // Send terminator 
            break;
        }
        // Byte stuffing 
        if(input[0] == '.') {
            send(sockfd, ".", 1, 0); 
        }
        // Replace \n with \r\n for wire format
        strip_newline(input);
        sprintf(cmd, "%s\r\n", input);
        send(sockfd, cmd, strlen(cmd), 0);
    }

    // Result
    if(strncmp(resp, "OK", 2) == 0) {
        printf("Mail delivered to %d recipient(s).\n", valid_recipients); 
    } else {
        printf("Delivery failed: %s\n", resp);
    }

    send_command(sockfd, "QUIT\r\n", resp); 
    close(sockfd);
}

void do_check_mailbox(const char* ip, int port) {
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in serv_addr;
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(port);
    inet_pton(AF_INET, ip, &serv_addr.sin_addr);

    if (connect(sockfd, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0) {
        perror("Connection failed"); return;
    }

    char resp[1024], cmd[1024], input[512];
    
    // Read Greeting
    read_line(sockfd, resp); 

    // Send Mode Request
    send_command(sockfd, "MODE RECV\r\n", resp);
    if(strcmp(resp, "OK") != 0) { 
        printf("Server error.\n"); 
        close(sockfd); 
        return; 
    }

    // AUTHENTICATION PHASE
    read_line(sockfd, resp); // Read "AUTH REQUIRED <nonce>"
    char nonce[20];
    if (sscanf(resp, "AUTH REQUIRED %s", nonce) != 1) {
        printf("Protocol error: No nonce received.\n"); 
        close(sockfd); 
        return;
    }

    int auth_success = 0;
    char username[50];
    
    for(int attempts = 0; attempts < 3; attempts++) { // Allow 3 retries 
        printf("Username: ");
        fgets(username, sizeof(username), stdin); 
        strip_newline(username);
        
        char password[50];
        printf("Password: "); 
        fgets(password, sizeof(password), stdin); 
        strip_newline(password);

        // Concatenate password + nonce and hash it 
        char raw_str[150];
        sprintf(raw_str, "%s%s", password, nonce);
        unsigned long hash = djb2(raw_str);

        // Send AUTH command 
        sprintf(cmd, "AUTH %s %lu\r\n", username, hash);
        send_command(sockfd, cmd, resp);

        if (strncmp(resp, "OK Welcome", 10) == 0) { 
            printf("Welcome, %s!\n", username);
            auth_success = 1;
            break;
        } else if (strncmp(resp, "ERR Too many failures", 21) == 0) { 
            printf("%s\n", resp);
            close(sockfd); 
            return;
        } else {
            printf("%s\n", resp); // Print standard ERR Authentication failed 
        }
    }
    
    if(!auth_success) { 
        close(sockfd); 
        return; 
    }

    // MAILBOX MENU PHASE
    while(1) {
        // Fetch fresh count to display in menu 
        send_command(sockfd, "COUNT\r\n", resp);
        int count = 0;
        sscanf(resp, "OK %d", &count);

        printf("\nMailbox for %s (%d message%s)\n", username, count, count == 1 ? "" : "s"); 
        printf("1. List all messages\n");
        printf("2. Read a message\n");
        printf("3. Delete a message\n");
        printf("4. Logout\n> ");

        char choice[10];
        fgets(choice, sizeof(choice), stdin);
        int opt = atoi(choice);

        if (opt == 1) { 
            // LIST MESSAGES
            send_command(sockfd, "LIST\r\n", resp); // Reads "OK X messages" 
            
            // Clean Tabular Format
            printf("\n%-4s | %-15s | %-25s | %-20s\n", "ID", "From", "Subject", "Date"); 
            printf("----------------------------------------------------------------------\n");
            
            while(1) {
                read_line(sockfd, resp);
                if (strcmp(resp, ".") == 0) break; // End of list
                
                // Parse the tab-separated string from the server
                char *id = strtok(resp, "\t");
                char *from = strtok(NULL, "\t");
                char *sub = strtok(NULL, "\t");
                char *date = strtok(NULL, "\t");
                
                if (id && from && sub && date) {
                    printf("%-4s | %-15s | %-25.25s | %-20s\n", id, from, sub, date);
                }
            }
        } 
        else if (opt == 2) { 
            // READ MESSAGE
            printf("Enter message ID: "); 
            fgets(input, sizeof(input), stdin); 
            strip_newline(input);
            
            sprintf(cmd, "READ %s\r\n", input);
            send_command(sockfd, cmd, resp);
            
            if (strncmp(resp, "OK", 2) == 0) { 
                printf("\n");
                while(1) {
                    read_line(sockfd, resp);
                    if (strcmp(resp, ".") == 0) break; 
                    
                    // Un-stuffing: If the line starts with "..", print it from the second character
                    if (resp[0] == '.' && resp[1] == '.') {
                        printf("%s\n", resp + 1);
                    } else {
                        printf("%s\n", resp);
                    }
                }
            } else {
                printf("%s\n", resp); // Prints "ERR No such message" 
            }
        } 
        else if (opt == 3) { 
            // DELETE MESSAGE
            printf("Enter message ID: ");
            fgets(input, sizeof(input), stdin); 
            strip_newline(input);
            
            sprintf(cmd, "DELETE %s\r\n", input);
            send_command(sockfd, cmd, resp);
            
            if (strncmp(resp, "OK Deleted", 10) == 0) { 
                printf("Message %s deleted.\n", input); 
            } else {
                printf("%s\n", resp); // Prints "ERR No such message" 
            }
        } 
        else if (opt == 4) { 
            // LOGOUT
            send_command(sockfd, "QUIT\r\n", resp);
            printf("Logged out.\n"); 
            close(sockfd);
            break;
        } 
        else {
            printf("Invalid option.\n");
        }
    }
}

int main(int argc, char* argv[]) {
    if(argc != 3) {
        printf("Expected format: ./smclient <ip> <port>\n"); 
        return 1;
    }

    char choice[10];
    while(1) {
        printf("\nConnected to SimpleMail server.\n");
        printf("1. Send a mail\n"); 
        printf("2. Check my mailbox\n"); 
        printf("3. Quit\n> "); 
        
        fgets(choice, sizeof(choice), stdin);
        int opt = atoi(choice);

        if (opt == 1) {
            do_send_mail(argv[1], atoi(argv[2]));
        } else if (opt == 2) {
            do_check_mailbox(argv[1], atoi(argv[2]));
        } else if (opt == 3) {
            printf("Goodbye.\n");
            break;
        } else {
            printf("Invalid option.\n");
        }
    }
    return 0;
}