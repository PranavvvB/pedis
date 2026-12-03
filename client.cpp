#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/ip.h>
#include <string>
#include <vector>
#include <iostream>

// helper function for error handling
static void die(const char *msg)
{
    int err = errno;
    std::cerr << "[" << err << "] " << msg << '\n';
    abort();
}

// helper function for outputting to stderr
static void msg(const char *msg)
{
    std::cerr << msg << '\n';
}

// deterministically reads n number of bytes from the fd
static int32_t read_all(int fd, uint8_t *buf, size_t n)
{
    while (n > 0)
    {
        ssize_t rv = read(fd, buf, n);
        if (rv <= 0)
        {
            return -1;
        }
        // if read is succesful, rv is the amount of bytes received
        assert((size_t)rv <= n);
        n -= (size_t)rv;
        buf += rv;
    }
    return 0;
}

// writes n number of bytes to the fd
static int32_t write_all(int fd, const uint8_t *buf, size_t n)
{
    while (n > 0)
    {
        ssize_t rv = write(fd, buf, n);
        if (rv <= 0)
        {
            return -1;
        }
        assert((size_t)rv <= n);
        n -= (size_t)rv;
        buf += rv;
    }
    return 0;
}

static void buf_append(std::vector<uint8_t> &buf, const uint8_t *data, size_t len)
{
    if (len == 0)
    {
        return;
    }
    buf.insert(buf.end(), data, data + len);
}

const size_t k_max_msg = 32 << 20; // 32 MiB
const size_t k_max_args = 1024;
enum
{
    RES_OK = 0,
    RES_ERR = 1,
    RES_NX = 2,
};

static int32_t send_req(int fd, const std::vector<std::string> &cmd)
{
    if (cmd.size() > k_max_args)
    {
        msg("too many arguments");
        return -1;
    }

    std::vector<uint8_t> body;
    uint32_t nstr = (uint32_t)cmd.size();
    buf_append(body, (const uint8_t *)&nstr, 4);
    for (const std::string &arg : cmd)
    {
        if (body.size() > k_max_msg - 4 || arg.size() > k_max_msg - body.size() - 4)
        {
            msg("request too large");
            return -1;
        }
        uint32_t len = (uint32_t)arg.size();
        buf_append(body, (const uint8_t *)&len, 4);
        buf_append(body, (const uint8_t *)arg.data(), arg.size());
    }

    uint32_t len = (uint32_t)body.size();
    std::vector<uint8_t> wbuf;
    buf_append(wbuf, (const uint8_t *)&len, 4);
    buf_append(wbuf, body.data(), body.size());
    return write_all(fd, wbuf.data(), wbuf.size());
}

static const char *status_name(uint32_t status)
{
    switch (status)
    {
    case RES_OK:
        return "OK";
    case RES_ERR:
        return "ERR";
    case RES_NX:
        return "NX";
    default:
        return "unknown";
    }
}

static int32_t read_res(int fd)
{
    std::vector<uint8_t> rbuf;
    rbuf.resize(4);
    errno = 0;
    int32_t err = read_all(fd, &rbuf[0], 4);
    if (err)
    {
        if (errno == 0)
        {
            msg("EOF");
        }
        else
        {
            msg("read() error: len");
        }
        return err;
    }

    uint32_t len = 0;
    memcpy(&len, rbuf.data(), 4);
    if (len < 4 || len > k_max_msg)
    {
        msg("invalid response length");
        return -1;
    }

    rbuf.resize(4 + len);
    err = read_all(fd, &rbuf[4], len);
    if (err)
    {
        msg("read() error: data");
        return err;
    }

    uint32_t status = 0;
    memcpy(&status, &rbuf[4], 4);
    uint32_t data_len = len - 4;
    printf("status:%u (%s) data:%.*s\n",
           status, status_name(status), data_len < 100 ? (int)data_len : 100, rbuf.data() + 8);
    return 0;
}

int main()
{
    // getting client file descriptor
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        die("socket()");
    }

    // connecting to server
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = ntohs(1234);
    addr.sin_addr.s_addr = ntohl(INADDR_LOOPBACK); // 127.0.0.1
    int rv = connect(fd, (const struct sockaddr *)&addr, sizeof(addr));
    if (rv)
    {
        die("connect");
    }

    // send pipelined key-value commands
    std::vector<std::vector<std::string>> query_list = {
        {"set", "greeting", "hello"},
        {"get", "greeting"},
        {"del", "greeting"},
        {"get", "greeting"},
        {"unknown"},
    };

    int exit_code = 0;
    for (const std::vector<std::string> &cmd : query_list)
    {
        int32_t err = send_req(fd, cmd);
        if (err)
        {
            exit_code = 1;
            goto L_DONE;
        }
    }

    for (size_t i = 0; i < query_list.size(); ++i)
    {
        int32_t err = read_res(fd);
        if (err)
        {
            exit_code = 1;
            goto L_DONE;
        }
    }

L_DONE:
    close(fd);
    return exit_code;
}