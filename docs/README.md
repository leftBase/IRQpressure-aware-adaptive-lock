# 구조
control + data plane에 1코어 6가상 코어 분할 우분투
irq_handler_entry/exit은 hw irq
 
 __do_softirq


① SampleRing을 every iteration (1/1), 128 slots로 고치고, ② run_sweeps.py의 기본 측정 길이를 --duration 5 (+ 0.5s warmup, Exp 2/3 cs=20 중복 제거)로 잡아두면 반응성과 전체 실험 시간(약 50~55분) 두 마리 토끼가 다 잡힙니다.

파이썬 그냥 우분투내에서 돌려도 될거같아

===
  • (보너스 꿀팁) 지금 VM이 Ubuntu Desktop이므로, 실제 실험 돌릴 때 SSH에서 아래 한 줄 치면 GUI 화면이 꺼져서 Ubuntu Server처럼 노이즈가 확 줄어듭니다(재부팅하면 다시 GUI 뜸):                           
    sudo systemctl stop gdm3                                                                                                                                                                              
                            3. sudo 귀찮을 때: 처음부터 관리자(root)로 바로 들어가기                                                                                                                                                
                                                                                                                                                                                                          
  로컬 실험 VM이므로 아래 1회 설정만 해두면 다시는 sudo나 비밀번호로 귀찮을 일이 없습니다.                                                                                                                
                                                                                                                                                                                                          
  (1) 현재 SSH(clyde) 터미널에서 아래 5줄 복붙 실행                                                                                                                                                       
                                                                                                                                                                                                          
    # 1) clyde 계정의 sudo 비밀번호 요구 해제                                                                                                                                                             
    echo "clyde ALL=(ALL:ALL) NOPASSWD:ALL" | sudo tee /etc/sudoers.d/99-clyde-nopasswd                                                                                                                   
    sudo chmod 440 /etc/sudoers.d/99-clyde-nopasswd                                                                                                                                                       
                                                                                                                                                                                                          
    # 2) root 비밀번호 설정 (원하는 비번 2번 입력)                                                                                                                                                        
    sudo passwd root                                                                                                                                                                                      
                                                                                                                                                                                                          
    # 3) SSH로 처음부터 root 로그인 허용                                                                                                                                                                  
    sudo sed -i 's/^#\?PermitRootLogin.*/PermitRootLogin yes/' /etc/ssh/sshd_config                                                                                                                       
    sudo systemctl restart ssh                                                                                                                                                                            
                                                                                                                                                                                                          
  (2) 이제부터 사용하는 법 (취향대로 둘 중 하나 선택!)                                                                                                                                                    
                                                                                                                                                                                                          
  • 방법 A (처음부터 root로 SSH 접속 — 제일 편함):                                                                                                                                                        
  Windows PowerShell에서 아예 이렇게 접속하면 열자마자 root# 프롬프트입니다! (sudo 칠 필요 없음!)                                                                                                         
    ssh root@192.168.14.128                                                                                                                                                                               
                                                                                                                                                                                                          
  • 방법 B (clyde로 들어가서 su처럼 바로 전환):                                                                                                                                                           
  ssh clyde@192.168.14.128 접속 후 아래 1단어만 치면 비밀번호 없이 즉시 root로 바뀝니다:                                                                                                                  
    sudo -i                                                                                                                                                                                               
  (참고: su -는 root 비번을 매번 물어보지만, sudo -i는 위 1번 설정 덕분에 비번 없이 0.1초 만에 root가 됩니다!)                      