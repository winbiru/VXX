# V++ HTTP API OOP example

## Chạy

Từ thư mục gốc của repository:

```bash
cd examples/api_project
./start_api_project.sh
```

Hoặc, khi `vpp` đã có trong `PATH`:

```bash
vpp examples/api_project/ứng dụng.vi
```

Server đọc cổng từ `cấu hình.thuộc tính`; mặc định là `8080`. Thay đổi
`port=8080` trong file đó trước khi chạy để dùng cổng khác.

## Kiến trúc OOP

`chính` là composition root: chỉ tạo object và nối dependency. Request được xử lý bằng
các instance chuyên trách, còn `Ứng Dụng Giao Diện Lập Trình` chỉ sở hữu vòng đời server:

```text
Cấu Hình Giao Diện Lập Trình
     │
     └──> Máy Chủ Giao Diện Lập Trình ──> Bộ Định Tuyến ──> Bộ Xử Lý Sức Khỏe
             │              │
             │              └──────────> Bộ Xử Lý Không Tìm Thấy
             │
             └──> Ứng Dụng Giao Diện Lập Trình
```

- `cấu hình.vi`: bao đóng nguồn cấu hình.
- `bộ xử lý.vi`: interface và các HTTP controller.
- `bộ định tuyến.vi`: định tuyến request, nhận controller qua constructor.
- `máy chủ.vi`: adapter vòng đời HTTP server, nhận router qua constructor.
- `ứng dụng.vi`: composition root dựng object graph; `Ứng Dụng Giao Diện Lập Trình` nhận server qua constructor.

Ví dụ hiện có một endpoint nghiệp vụ; route không tồn tại đi qua controller 404 riêng.

## Health

```bash
curl -s http://localhost:8080/health
```

Endpoint trả JSON `true`. Các path khác trả `404` với JSON `null`.
